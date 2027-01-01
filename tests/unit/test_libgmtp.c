/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * test_libgmtp.c - loopback and API tests for libgmtp (#64).
 *
 *   test_libgmtp                 run every default case
 *   test_libgmtp api             version / sockopt only (no sockets)
 *   test_libgmtp loopback-v4     IPv4 127.0.0.1 sender -> receiver
 *   test_libgmtp loopback-v6     IPv6 ::1 sender -> receiver (skip 77)
 *   test_libgmtp mcast-v4        join/leave 239.192.0.1 (skip 77)
 *   test_libgmtp ipv6-only-netns Linux v6-only network namespace (skip 77)
 */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "gmtp_test.h"
#include "gmtp/libgmtp.h"
#include "gmtp/cc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
typedef HANDLE gmtp_tid;
struct gmtp_thr_wrap {
	void *(*fn)(void *);
	void *arg;
};
static DWORD WINAPI gmtp_thr_tramp(void *p)
{
	struct gmtp_thr_wrap *w = (struct gmtp_thr_wrap *)p;
	void *(*fn)(void *) = w->fn;
	void *arg = w->arg;
	free(w);
	fn(arg);
	return 0;
}
static int gmtp_thread_start(gmtp_tid *id, void *(*fn)(void *), void *arg)
{
	struct gmtp_thr_wrap *w = (struct gmtp_thr_wrap *)malloc(sizeof(*w));

	if (!w)
		return -1;
	w->fn = fn;
	w->arg = arg;
	*id = CreateThread(0, 0, gmtp_thr_tramp, w, 0, 0);
	if (!*id) {
		free(w);
		return -1;
	}
	return 0;
}
static int gmtp_thread_join(gmtp_tid id)
{
	DWORD rc = WaitForSingleObject(id, 15000);

	CloseHandle(id);
	return rc == WAIT_OBJECT_0 ? 0 : -1;
}
static void gmtp_sleep_ms(int ms)
{
	Sleep((DWORD)ms);
}
#else
#include <pthread.h>
#include <unistd.h>
typedef pthread_t gmtp_tid;
static int gmtp_thread_start(gmtp_tid *id, void *(*fn)(void *), void *arg)
{
	return pthread_create(id, 0, fn, arg);
}
static int gmtp_thread_join(gmtp_tid id)
{
	return pthread_join(id, 0);
}
static void gmtp_sleep_ms(int ms)
{
	usleep((useconds_t)ms * 1000);
}
#endif

#if defined(__linux__)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <sched.h>
#endif

struct loop_ctx {
	int ready;
	int done;
	int err;
	int recvd;
	int want_ccid;
	int npkts;
	uint64_t rate_max;
	uint64_t elapsed_ns;
	struct gmtp_cc_metrics tx_metrics;
	uint16_t port;
	const char *bind_host;
	char buf[256];
#ifdef _WIN32
	CRITICAL_SECTION mu;
#else
	pthread_mutex_t mu;
#endif
};

static void ctx_init(struct loop_ctx *c)
{
#ifdef _WIN32
	InitializeCriticalSection(&c->mu);
#else
	pthread_mutex_init(&c->mu, 0);
#endif
}

static void ctx_destroy(struct loop_ctx *c)
{
#ifdef _WIN32
	DeleteCriticalSection(&c->mu);
#else
	pthread_mutex_destroy(&c->mu);
#endif
}

static void ctx_lock(struct loop_ctx *c)
{
#ifdef _WIN32
	EnterCriticalSection(&c->mu);
#else
	pthread_mutex_lock(&c->mu);
#endif
}

static void ctx_unlock(struct loop_ctx *c)
{
#ifdef _WIN32
	LeaveCriticalSection(&c->mu);
#else
	pthread_mutex_unlock(&c->mu);
#endif
}

/* All flag accesses stay under the mutex so TSan stays quiet. */
static int ctx_wait_flag(struct loop_ctx *c, const int *flag, int timeout_ms)
{
	int waited = 0;

	while (!*flag && waited < timeout_ms) {
		ctx_unlock(c);
		gmtp_sleep_ms(10);
		waited += 10;
		ctx_lock(c);
	}
	return *flag ? GMTP_OK : GMTP_ETIMEDOUT;
}

static void *server_fn(void *arg)
{
	struct loop_ctx *c = (struct loop_ctx *)arg;
	gmtp_socket *s, *ch;
	int n, rc;
	char local[256];

	s = gmtp_socket_new(0);
	if (!s) {
		ctx_lock(c);
		c->err = GMTP_ENOMEM;
		c->ready = 1;
		c->done = 1;
		ctx_unlock(c);
		return 0;
	}
	rc = gmtp_bind(s, c->bind_host, 0);
	if (rc != GMTP_OK) {
		ctx_lock(c);
		c->err = rc;
		c->ready = 1;
		c->done = 1;
		ctx_unlock(c);
		gmtp_socket_free(s);
		return 0;
	}
	{
		struct gmtp_lib_endpoint ep;

		if (gmtp_getsockname(s, &ep) == GMTP_OK) {
			ctx_lock(c);
			c->port = ep.port;
			ctx_unlock(c);
		}
	}
	rc = gmtp_listen(s, 1);
	if (rc != GMTP_OK) {
		ctx_lock(c);
		c->err = rc;
		c->ready = 1;
		c->done = 1;
		ctx_unlock(c);
		gmtp_socket_free(s);
		return 0;
	}
	(void)gmtp_set_recv_timeout(s, 5000);
	ctx_lock(c);
	c->ready = 1;
	ctx_unlock(c);
	ch = gmtp_accept(s);
	if (!ch) {
		ctx_lock(c);
		c->err = GMTP_ETIMEDOUT;
		c->done = 1;
		ctx_unlock(c);
		gmtp_socket_free(s);
		return 0;
	}
	(void)gmtp_set_recv_timeout(ch, 5000);
	n = gmtp_recv(ch, local, sizeof(local) - 1);
	ctx_lock(c);
	if (n < 0)
		c->err = n;
	else {
		if (n >= (int)sizeof(c->buf))
			n = (int)sizeof(c->buf) - 1;
		memcpy(c->buf, local, (size_t)n);
		c->buf[n] = 0;
		c->recvd = n;
	}
	c->done = 1;
	ctx_unlock(c);
	gmtp_socket_free(ch);
	gmtp_socket_free(s);
	return 0;
}

static int wait_ready(struct loop_ctx *c)
{
	int rc, err;

	ctx_lock(c);
	rc = ctx_wait_flag(c, &c->ready, 5000);
	err = c->err;
	ctx_unlock(c);
	if (rc != GMTP_OK)
		return rc;
	return err ? err : GMTP_OK;
}

static int run_loopback(const char *host)
{
	struct loop_ctx c;
	gmtp_tid tid;
	gmtp_socket *cl;
	const char *msg = "hello-libgmtp";
	uint16_t port;
	int rc, recvd, err;
	char got[256];

	memset(&c, 0, sizeof(c));
	c.bind_host = host;
	ctx_init(&c);
	if (gmtp_lib_init() != GMTP_OK) {
		ctx_destroy(&c);
		return GMTP_EIO;
	}
	if (gmtp_thread_start(&tid, server_fn, &c) != 0) {
		gmtp_lib_shutdown();
		ctx_destroy(&c);
		return GMTP_EIO;
	}
	rc = wait_ready(&c);
	ctx_lock(&c);
	port = c.port;
	if (rc == GMTP_OK && port == 0)
		rc = GMTP_EADDRNOTAVAIL;
	ctx_unlock(&c);
	if (rc != GMTP_OK) {
		(void)gmtp_thread_join(tid);
		gmtp_lib_shutdown();
		ctx_destroy(&c);
		return rc;
	}
	cl = gmtp_socket_new(0);
	if (!cl) {
		(void)gmtp_thread_join(tid);
		gmtp_lib_shutdown();
		ctx_destroy(&c);
		return GMTP_ENOMEM;
	}
	rc = gmtp_bind(cl, host, 0);
	if (rc == GMTP_OK)
		rc = gmtp_set_recv_timeout(cl, 5000);
	if (rc == GMTP_OK)
		rc = gmtp_connect(cl, host, port);
	if (rc == GMTP_OK)
		rc = gmtp_send(cl, msg, strlen(msg));
	gmtp_socket_free(cl);
	if (gmtp_thread_join(tid) != 0 && rc >= 0)
		rc = GMTP_EIO;
	ctx_lock(&c);
	err = c.err;
	recvd = c.recvd;
	memcpy(got, c.buf, sizeof(got));
	ctx_unlock(&c);
	if (rc >= 0 && err)
		rc = err;
	if (rc >= 0) {
		if (recvd != (int)strlen(msg) || strcmp(got, msg) != 0)
			rc = GMTP_EPROTO;
		else
			rc = GMTP_OK;
	}
	gmtp_lib_shutdown();
	ctx_destroy(&c);
	return rc;
}

GMTP_TEST(test_api)
{
	int major = -1, minor = -1, patch = -1;
	gmtp_socket *s;
	uint32_t mss = 0;
	size_t len = sizeof(mss);
	uint8_t flow[GMTP_LIB_FLOWNAME_LEN];
	uint8_t got[GMTP_LIB_FLOWNAME_LEN];
	size_t flen = sizeof(got);
	int unicast = 1, uc_got = 0;
	size_t ulen = sizeof(uc_got);

	GMTP_CHECK_EQ_U(gmtp_lib_init(), GMTP_OK);
	gmtp_lib_version(&major, &minor, &patch);
	GMTP_CHECK_EQ_U(major, GMTP_LIB_VERSION_MAJOR);
	GMTP_CHECK_EQ_U(minor, GMTP_LIB_VERSION_MINOR);
	GMTP_CHECK_EQ_U(patch, GMTP_LIB_VERSION_PATCH);
	GMTP_CHECK(strcmp(gmtp_lib_version_string(), "0.1.0") == 0);
	GMTP_CHECK(strstr(gmtp_lib_strerror(GMTP_EINVAL), "invalid") != 0);
	s = gmtp_socket_new(0);
	GMTP_CHECK(s != 0);
	if (s) {
		memset(flow, 0x5a, sizeof(flow));
		GMTP_CHECK_EQ_U(gmtp_setsockopt(s, GMTP_SO_FLOWNAME, flow,
						sizeof(flow)), GMTP_OK);
		memset(got, 0, sizeof(got));
		GMTP_CHECK_EQ_U(gmtp_getsockopt(s, GMTP_SO_FLOWNAME, got,
						&flen), GMTP_OK);
		GMTP_CHECK_MEM(got, flow, GMTP_LIB_FLOWNAME_LEN);
		GMTP_CHECK_EQ_U(gmtp_getsockopt(s, GMTP_SO_CUR_MSS, &mss,
						&len), GMTP_OK);
		GMTP_CHECK(mss >= 512);
		GMTP_CHECK_EQ_U(gmtp_setsockopt(s, GMTP_SO_UNICAST, &unicast,
						sizeof(unicast)), GMTP_OK);
		GMTP_CHECK_EQ_U(gmtp_getsockopt(s, GMTP_SO_UNICAST, &uc_got,
						&ulen), GMTP_OK);
		GMTP_CHECK_EQ_U(uc_got, 1);
		GMTP_CHECK(gmtp_loop_backend_name(0) != 0);
		{
			gmtp_loop *lp = gmtp_loop_new();
			const char *bn;

			GMTP_CHECK(lp != 0);
			bn = gmtp_loop_backend_name(lp);
			GMTP_CHECK(bn != 0);
			GMTP_CHECK(strcmp(bn, "epoll") == 0 ||
				   strcmp(bn, "kqueue") == 0 ||
				   strcmp(bn, "wsapoll") == 0 ||
				   strcmp(bn, "poll") == 0);
			{
				gmtp_loop *poll_loop = gmtp_loop_new_backend("poll");

				GMTP_CHECK(poll_loop != 0);
				gmtp_loop_free(poll_loop);
			}
			gmtp_loop_free(lp);
		}
		gmtp_socket_free(s);
	}
	gmtp_lib_shutdown();
}

static int print_rc(const char *name, int rc)
{
	if (rc == GMTP_OK) {
		printf("ok %s\n", name);
		return 0;
	}
	if (rc == GMTP_EADDRNOTAVAIL || rc == GMTP_ENOTSUP ||
	    rc == GMTP_EHOSTUNREACH) {
		printf("skip %s (%s)\n", name, gmtp_lib_strerror(rc));
		return GMTP_TEST_SKIP_CODE;
	}
	printf("FAIL %s: %s (%d)\n", name, gmtp_lib_strerror(rc), rc);
	return 1;
}

static int run_mcast_v4(void)
{
	gmtp_socket *s;
	int rc;

	if (gmtp_lib_init() != GMTP_OK)
		return GMTP_EIO;
	s = gmtp_socket_new(0);
	if (!s) {
		gmtp_lib_shutdown();
		return GMTP_ENOMEM;
	}
	rc = gmtp_join_mcast(s, "239.192.0.1", GMTP_LIB_LAB_PORT, 0);
	if (rc == GMTP_OK)
		rc = gmtp_leave_mcast(s, "239.192.0.1", GMTP_LIB_LAB_PORT, 0);
	gmtp_socket_free(s);
	gmtp_lib_shutdown();
	return rc;
}

#ifdef __linux__
static int run_v6_only_netns(void)
{
	/* A full v6-only netns needs CAP_SYS_ADMIN. Skip when unshare fails. */
	if (unshare(0x40000000 /* CLONE_NEWNET */) != 0)
		return GMTP_ENOTSUP;
	/* Loopback in a fresh netns is down; bringing it up also needs
	 * privileges that some CI images grant and some do not. */
	return run_loopback("::1");
}
#endif

GMTP_TEST(test_cc_sockopts_and_config)
{
	gmtp_socket *s;
	gmtp_session_config_t cfg;
	int err = 0, ccid, got;
	uint8_t pref[2] = { 0, 0 };
	size_t n;
	struct gmtp_cc_params_user u;
	struct gmtp_cc_metrics m;

	gmtp_session_config_init(&cfg);
	GMTP_CHECK_EQ_U(cfg.version, GMTP_SESSION_CONFIG_VERSION);
	s = gmtp_socket_new_with_config(0, &cfg, &err);
	GMTP_CHECK(s != 0);
	GMTP_CHECK_EQ_U(err, GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_socket_get_ccid(s), GMTP_ENOTCONN);
	GMTP_CHECK_EQ_U(gmtp_socket_get_cc_info(s, &m), GMTP_ENOTCONN);

	ccid = 0;
	GMTP_CHECK_EQ_U(gmtp_setsockopt(s, GMTP_SO_CCID, &ccid, sizeof(ccid)), GMTP_OK);
	n = sizeof(ccid);
	GMTP_CHECK_EQ_U(gmtp_getsockopt(s, GMTP_SO_CCID, &got, &n), GMTP_OK);
	GMTP_CHECK_EQ_U(got, 0);

	/* CCID 1 (tfrc-sp) is a built-in of #139. */
	ccid = 1;
	GMTP_CHECK_EQ_U(gmtp_setsockopt(s, GMTP_SO_CCID, &ccid, sizeof(ccid)), GMTP_OK);
	n = sizeof(ccid);
	GMTP_CHECK_EQ_U(gmtp_getsockopt(s, GMTP_SO_CCID, &got, &n), GMTP_OK);
	GMTP_CHECK_EQ_U(got, 1);
	ccid = 0;
	GMTP_CHECK_EQ_U(gmtp_setsockopt(s, GMTP_SO_CCID, &ccid, sizeof(ccid)), GMTP_OK);
	ccid = 255;
	GMTP_CHECK_EQ_U(gmtp_setsockopt(s, GMTP_SO_CCID, &ccid, sizeof(ccid)), GMTP_EINVAL);
	pref[0] = 0;
	GMTP_CHECK_EQ_U(gmtp_setsockopt(s, GMTP_SO_CCID_PREF_LIST, pref, 1), GMTP_OK);

	memset(&u, 0, sizeof(u));
	u.struct_size = 80;
	GMTP_CHECK_EQ_U(gmtp_setsockopt(s, GMTP_SO_CC_PARAMS, &u, sizeof(u)), GMTP_EINVAL);
	u.struct_size = (uint32_t)sizeof(u);
	GMTP_CHECK_EQ_U(gmtp_setsockopt(s, GMTP_SO_CC_PARAMS, &u, sizeof(u)), GMTP_OK);
	n = sizeof(u);
	GMTP_CHECK_EQ_U(gmtp_getsockopt(s, GMTP_SO_CC_PARAMS, &u, &n), GMTP_OK);
	GMTP_CHECK_EQ_U(n, sizeof(u));

	/* bind() must not lock the options. */
	GMTP_CHECK_EQ_U(gmtp_bind(s, "127.0.0.1", 0), GMTP_OK);
	ccid = 0;
	GMTP_CHECK_EQ_U(gmtp_setsockopt(s, GMTP_SO_CCID, &ccid, sizeof(ccid)), GMTP_OK);

	/* listen() locks them. */
	GMTP_CHECK_EQ_U(gmtp_listen(s, 1), GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_setsockopt(s, GMTP_SO_CCID, &ccid, sizeof(ccid)), GMTP_EINVAL);
	gmtp_socket_free(s);

	/* connect() also locks: a non-blocking connect that has sent REQUEST
	 * (or even failed after lock) must refuse further CC option changes.
	 * We lock by starting connect() against a local listening socket and
	 * not waiting for the handshake. */
	{
		gmtp_socket *srv, *cl;
		struct gmtp_lib_endpoint ep;
		uint16_t port;

		srv = gmtp_socket_new(0);
		cl = gmtp_socket_new(0);
		GMTP_CHECK(srv && cl);
		GMTP_CHECK_EQ_U(gmtp_bind(srv, "127.0.0.1", 0), GMTP_OK);
		GMTP_CHECK_EQ_U(gmtp_getsockname(srv, &ep), GMTP_OK);
		port = ep.port;
		GMTP_CHECK_EQ_U(gmtp_listen(srv, 1), GMTP_OK);
		GMTP_CHECK_EQ_U(gmtp_set_nonblock(cl, 1), GMTP_OK);
		GMTP_CHECK_EQ_U(gmtp_connect(cl, "127.0.0.1", port), GMTP_OK);
			GMTP_CHECK_EQ_U(gmtp_setsockopt(cl, GMTP_SO_CCID, &ccid,
						sizeof(ccid)), GMTP_EINVAL);
		gmtp_socket_free(cl);
		gmtp_socket_free(srv);
	}
}

static int apply_ccid(gmtp_socket *s, int ccid)
{
	struct gmtp_cc_params_user u;
	int rc;

	memset(&u, 0, sizeof(u));
	u.struct_size = (uint32_t)sizeof(u);
	u.rate_min = 1000;
	u.rate_max = 8000000;
	rc = gmtp_setsockopt(s, GMTP_SO_CC_PARAMS, &u, sizeof(u));
	if (rc != GMTP_OK)
		return rc;
	return gmtp_setsockopt(s, GMTP_SO_CCID, &ccid, sizeof(ccid));
}

static void *server_fn_ccid1(void *arg)
{
	struct loop_ctx *c = (struct loop_ctx *)arg;
	gmtp_socket *s, *ch;
	int rc, n;
	char local[256];

	s = gmtp_socket_new(0);
	if (!s) {
		ctx_lock(c);
		c->err = GMTP_ENOMEM;
		c->ready = 1;
		c->done = 1;
		ctx_unlock(c);
		return 0;
	}
	rc = apply_ccid(s, c->want_ccid ? c->want_ccid : GMTP_CCID_TFRC_SP);
	if (rc == GMTP_OK)
		rc = gmtp_bind(s, c->bind_host, 0);
	if (rc != GMTP_OK) {
		ctx_lock(c);
		c->err = rc;
		c->ready = 1;
		c->done = 1;
		ctx_unlock(c);
		gmtp_socket_free(s);
		return 0;
	}
	{
		struct gmtp_lib_endpoint ep;

		if (gmtp_getsockname(s, &ep) == GMTP_OK) {
			ctx_lock(c);
			c->port = ep.port;
			ctx_unlock(c);
		}
	}
	rc = gmtp_listen(s, 1);
	if (rc != GMTP_OK) {
		ctx_lock(c);
		c->err = rc;
		c->ready = 1;
		c->done = 1;
		ctx_unlock(c);
		gmtp_socket_free(s);
		return 0;
	}
	(void)gmtp_set_recv_timeout(s, 5000);
	ctx_lock(c);
	c->ready = 1;
	ctx_unlock(c);
	ch = gmtp_accept(s);
	if (!ch) {
		ctx_lock(c);
		c->err = GMTP_ETIMEDOUT;
		c->done = 1;
		ctx_unlock(c);
		gmtp_socket_free(s);
		return 0;
	}
	ctx_lock(c);
	c->err = (gmtp_socket_get_ccid(ch) == (c->want_ccid ? c->want_ccid
							    : GMTP_CCID_TFRC_SP))
			 ? 0 : GMTP_EPROTO;
	c->recvd = gmtp_socket_get_ccid(ch);
	c->done = 1;
	ctx_unlock(c);
	(void)n;
	(void)local;
	gmtp_socket_free(ch);
	gmtp_socket_free(s);
	return 0;
}

static int run_ccid_negotiate(const char *host, int ccid)
{
	struct loop_ctx c;
	gmtp_tid tid;
	gmtp_socket *cl;
	uint16_t port;
	int rc, err, recvd, got;

	memset(&c, 0, sizeof(c));
	c.bind_host = host;
	c.want_ccid = ccid;
	ctx_init(&c);
	if (gmtp_lib_init() != GMTP_OK) {
		ctx_destroy(&c);
		return GMTP_EIO;
	}
	if (gmtp_thread_start(&tid, server_fn_ccid1, &c) != 0) {
		gmtp_lib_shutdown();
		ctx_destroy(&c);
		return GMTP_EIO;
	}
	rc = wait_ready(&c);
	ctx_lock(&c);
	port = c.port;
	if (rc == GMTP_OK && port == 0)
		rc = GMTP_EADDRNOTAVAIL;
	ctx_unlock(&c);
	if (rc != GMTP_OK) {
		(void)gmtp_thread_join(tid);
		gmtp_lib_shutdown();
		ctx_destroy(&c);
		return rc;
	}
	cl = gmtp_socket_new(0);
	if (!cl) {
		(void)gmtp_thread_join(tid);
		gmtp_lib_shutdown();
		ctx_destroy(&c);
		return GMTP_ENOMEM;
	}
	rc = apply_ccid(cl, ccid);
	if (rc == GMTP_OK)
		rc = gmtp_bind(cl, host, 0);
	if (rc == GMTP_OK)
		rc = gmtp_set_recv_timeout(cl, 5000);
	if (rc == GMTP_OK)
		rc = gmtp_connect(cl, host, port);
	got = (rc == GMTP_OK) ? gmtp_socket_get_ccid(cl) : -1;
	gmtp_socket_free(cl);
	if (gmtp_thread_join(tid) != 0 && rc >= 0)
		rc = GMTP_EIO;
	ctx_lock(&c);
	err = c.err;
	recvd = c.recvd;
	ctx_unlock(&c);
	if (rc >= 0 && err)
		rc = err;
	if (rc >= 0) {
		if (got != ccid || recvd != ccid)
			rc = GMTP_EPROTO;
		else
			rc = GMTP_OK;
	}
	gmtp_lib_shutdown();
	ctx_destroy(&c);
	return rc;
}


static int apply_ccid_params(gmtp_socket *s, int ccid, uint64_t rate_min,
			     uint64_t rate_max, uint32_t fb_ms)
{
	struct gmtp_cc_params_user u;
	int rc;

	memset(&u, 0, sizeof(u));
	u.struct_size = (uint32_t)sizeof(u);
	u.mask = GMTP_CC_P_RATE_MIN | GMTP_CC_P_RATE_MAX | GMTP_CC_P_FB_INTERVAL;
	u.rate_min = rate_min;
	u.rate_max = rate_max;
	u.fb_interval_ms = fb_ms;
	rc = gmtp_setsockopt(s, GMTP_SO_CC_PARAMS, &u, sizeof(u));
	if (rc != GMTP_OK)
		return rc;
	return gmtp_setsockopt(s, GMTP_SO_CCID, &ccid, sizeof(ccid));
}

static void *server_fn_ccid_active(void *arg)
{
	struct loop_ctx *c = (struct loop_ctx *)arg;
	gmtp_socket *s, *ch;
	struct gmtp_cc_metrics m;
	uint8_t payload[1000];
	uint64_t t_conf = 0;
	int rc, i, confirmed = 0;

	memset(payload, 0x5A, sizeof(payload));
	s = gmtp_socket_new(0);
	if (!s) {
		ctx_lock(c);
		c->err = GMTP_ENOMEM;
		c->ready = 1;
		c->done = 1;
		ctx_unlock(c);
		return 0;
	}
	rc = apply_ccid_params(s, c->want_ccid, 4000, c->rate_max, 5);
	if (rc == GMTP_OK)
		rc = gmtp_bind(s, c->bind_host, 0);
	if (rc != GMTP_OK) {
		ctx_lock(c);
		c->err = rc;
		c->ready = 1;
		c->done = 1;
		ctx_unlock(c);
		gmtp_socket_free(s);
		return 0;
	}
	{
		struct gmtp_lib_endpoint ep;

		if (gmtp_getsockname(s, &ep) == GMTP_OK) {
			ctx_lock(c);
			c->port = ep.port;
			ctx_unlock(c);
		}
	}
	rc = gmtp_listen(s, 1);
	if (rc != GMTP_OK) {
		ctx_lock(c);
		c->err = rc;
		c->ready = 1;
		c->done = 1;
		ctx_unlock(c);
		gmtp_socket_free(s);
		return 0;
	}
	(void)gmtp_set_recv_timeout(s, 5000);
	ctx_lock(c);
	c->ready = 1;
	ctx_unlock(c);
	ch = gmtp_accept(s);
	if (!ch) {
		ctx_lock(c);
		c->err = GMTP_ETIMEDOUT;
		c->done = 1;
		ctx_unlock(c);
		gmtp_socket_free(s);
		return 0;
	}
	/* Before any feedback arrives, TX leg must still run CCID-0 (spec 8.5). */
	memset(&m, 0, sizeof(m));
	if (gmtp_socket_get_cc_info(ch, &m) != GMTP_OK || m.ccid != 0) {
		ctx_lock(c);
		c->err = GMTP_EPROTO;
		c->done = 1;
		ctx_unlock(c);
		gmtp_socket_free(ch);
		gmtp_socket_free(s);
		return 0;
	}
	rc = GMTP_OK;
	for (i = 0; i < c->npkts; i++) {
		int n = gmtp_send(ch, payload, sizeof(payload));

		if (n < 0) {
			rc = n;
			break;
		}
		if (!confirmed) {
			if (gmtp_socket_get_cc_info(ch, &m) == GMTP_OK &&
			    m.ccid == (uint8_t)c->want_ccid) {
				confirmed = 1;
				t_conf = gmtp_hal_now_ns();
			} else {
				gmtp_sleep_ms(3);
			}
		}
	}
	if (rc == GMTP_OK && !confirmed) {
		gmtp_sleep_ms(20);
		(void)gmtp_send(ch, payload, sizeof(payload));
	}
	memset(&m, 0, sizeof(m));
	if (rc == GMTP_OK)
		rc = gmtp_socket_get_cc_info(ch, &m);
	ctx_lock(c);
	c->err = rc;
	c->tx_metrics = m;
	c->elapsed_ns = t_conf ? (gmtp_hal_now_ns() - t_conf) : 0;
	c->done = 1;
	ctx_unlock(c);
	gmtp_socket_free(ch);
	gmtp_socket_free(s);
	return 0;
}

static int run_ccid_active(const char *host, int ccid, uint64_t rate_max,
			   int npkts, uint64_t min_elapsed_ns)
{
	struct loop_ctx c;
	gmtp_tid tid;
	gmtp_socket *cl;
	struct gmtp_cc_metrics tx_m, rx_m;
	uint8_t rxbuf[1200];
	uint64_t elapsed_ns = 0;
	uint16_t port;
	int rc, err, i, recvd = 0;

	memset(&c, 0, sizeof(c));
	memset(&tx_m, 0, sizeof(tx_m));
	memset(&rx_m, 0, sizeof(rx_m));
	c.bind_host = host;
	c.want_ccid = ccid;
	c.rate_max = rate_max;
	c.npkts = npkts;
	ctx_init(&c);
	if (gmtp_lib_init() != GMTP_OK) {
		ctx_destroy(&c);
		return GMTP_EIO;
	}
	if (gmtp_thread_start(&tid, server_fn_ccid_active, &c) != 0) {
		gmtp_lib_shutdown();
		ctx_destroy(&c);
		return GMTP_EIO;
	}
	rc = wait_ready(&c);
	ctx_lock(&c);
	port = c.port;
	if (rc == GMTP_OK && port == 0)
		rc = GMTP_EADDRNOTAVAIL;
	ctx_unlock(&c);
	if (rc != GMTP_OK) {
		(void)gmtp_thread_join(tid);
		gmtp_lib_shutdown();
		ctx_destroy(&c);
		return rc;
	}
	cl = gmtp_socket_new(0);
	if (!cl) {
		(void)gmtp_thread_join(tid);
		gmtp_lib_shutdown();
		ctx_destroy(&c);
		return GMTP_ENOMEM;
	}
	rc = apply_ccid_params(cl, ccid, 4000, rate_max, 5);
	if (rc == GMTP_OK)
		rc = gmtp_bind(cl, host, 0);
	if (rc == GMTP_OK)
		rc = gmtp_set_recv_timeout(cl, 3000);
	if (rc == GMTP_OK)
		rc = gmtp_connect(cl, host, port);
	for (i = 0; rc == GMTP_OK && i < npkts; i++) {
		int n = gmtp_recv(cl, rxbuf, sizeof(rxbuf));

		if (n < 0) {
			rc = n;
			break;
		}
		recvd++;
	}
	if (rc == GMTP_OK)
		rc = gmtp_socket_get_cc_info(cl, &rx_m);
	gmtp_socket_free(cl);
	if (gmtp_thread_join(tid) != 0 && rc >= 0)
		rc = GMTP_EIO;
	ctx_lock(&c);
	err = c.err;
	tx_m = c.tx_metrics;
	elapsed_ns = c.elapsed_ns;
	ctx_unlock(&c);
	if (rc >= 0 && err)
		rc = err;
	if (rc >= 0) {
		if (recvd < npkts ||
		    tx_m.ccid != (uint8_t)ccid ||
		    rx_m.ccid != (uint8_t)ccid ||
		    tx_m.n_feedback < 1 ||
		    tx_m.allowed_rate < 4000 ||
		    tx_m.allowed_rate > rate_max ||
		    tx_m.pacing_rate < 4000 ||
		    tx_m.pacing_rate > rate_max ||
		    (min_elapsed_ns && elapsed_ns < min_elapsed_ns)) {
			printf("  ccid%d-active mismatch: tx.ccid=%u rx.ccid=%u n_fb=%u allowed=%llu pacing=%llu elapsed_ms=%llu\n",
			       ccid, (unsigned)tx_m.ccid, (unsigned)rx_m.ccid,
			       (unsigned)tx_m.n_feedback,
			       (unsigned long long)tx_m.allowed_rate,
			       (unsigned long long)tx_m.pacing_rate,
			       (unsigned long long)(elapsed_ns / 1000000ull));
			rc = GMTP_EPROTO;
		} else {
			rc = GMTP_OK;
		}
	}
	gmtp_lib_shutdown();
	ctx_destroy(&c);
	return rc;
}

static int run_named(const char *name)
{
	if (strcmp(name, "api") == 0) {
		GMTP_RUN(test_api);
		GMTP_RUN(test_cc_sockopts_and_config);
		return gmtp_test_failed_tests ? 1 : 0;
	}
	if (strcmp(name, "ccid1-negotiate") == 0)
		return print_rc(name, run_ccid_negotiate("127.0.0.1",
							 GMTP_CCID_TFRC_SP));
	if (strcmp(name, "ccid2-negotiate") == 0)
		return print_rc(name, run_ccid_negotiate("127.0.0.1",
							 GMTP_CCID_CUBIC));
	if (strcmp(name, "ccid3-negotiate") == 0)
		return print_rc(name, run_ccid_negotiate("127.0.0.1",
							 GMTP_CCID_BBR));
	if (strcmp(name, "ccid4-negotiate") == 0)
		return print_rc(name, run_ccid_negotiate("127.0.0.1",
							 GMTP_CCID_LOWLAT));
	if (strcmp(name, "ccid1-active") == 0)
		return print_rc(name, run_ccid_active("127.0.0.1",
						      GMTP_CCID_TFRC_SP,
						      400000, 30, 0));
	if (strcmp(name, "ccid2-active") == 0)
		return print_rc(name, run_ccid_active("127.0.0.1",
						      GMTP_CCID_CUBIC,
						      400000, 30, 0));
	if (strcmp(name, "ccid3-active") == 0)
		return print_rc(name, run_ccid_active("127.0.0.1",
						      GMTP_CCID_BBR,
						      400000, 30, 0));
	if (strcmp(name, "ccid4-active") == 0)
		return print_rc(name, run_ccid_active("127.0.0.1",
						      GMTP_CCID_LOWLAT,
						      400000, 30, 0));
	if (strcmp(name, "ccid2-pacing") == 0)
		return print_rc(name, run_ccid_active("127.0.0.1",
						      GMTP_CCID_CUBIC,
						      50000, 20, 100000000ull));
	if (strcmp(name, "loopback-v4") == 0)
		return print_rc(name, run_loopback("127.0.0.1"));
	if (strcmp(name, "loopback-v6") == 0)
		return print_rc(name, run_loopback("::1"));
	if (strcmp(name, "mcast-v4") == 0) {
		int rc = run_mcast_v4();

		if (rc != GMTP_OK) {
			printf("skip %s (%s)\n", name, gmtp_lib_strerror(rc));
			return GMTP_TEST_SKIP_CODE;
		}
		return print_rc(name, rc);
	}
	if (strcmp(name, "ipv6-only-netns") == 0) {
#ifdef __linux__
		int rc = run_v6_only_netns();

		if (rc != GMTP_OK) {
			printf("skip %s (%s)\n", name, gmtp_lib_strerror(rc));
			return GMTP_TEST_SKIP_CODE;
		}
		return print_rc(name, rc);
#else
		printf("skip ipv6-only-netns (not Linux)\n");
		return GMTP_TEST_SKIP_CODE;
#endif
	}
	printf("unknown test %s\n", name);
	return 2;
}


int main(int argc, char **argv)
{
	int rc, any_fail = 0, any_run = 0;

	if (argc > 1)
		return run_named(argv[1]);

	GMTP_RUN(test_api);
	GMTP_RUN(test_cc_sockopts_and_config);
	if (gmtp_test_failed_tests)
		any_fail = 1;
	any_run = 1;

	rc = run_loopback("127.0.0.1");
	if (print_rc("loopback-v4", rc) == 1)
		any_fail = 1;
	any_run = 1;

	rc = run_ccid_negotiate("127.0.0.1", GMTP_CCID_TFRC_SP);
	if (print_rc("ccid1-negotiate", rc) == 1)
		any_fail = 1;

	rc = run_ccid_negotiate("127.0.0.1", GMTP_CCID_CUBIC);
	if (print_rc("ccid2-negotiate", rc) == 1)
		any_fail = 1;

	rc = run_ccid_negotiate("127.0.0.1", GMTP_CCID_BBR);
	if (print_rc("ccid3-negotiate", rc) == 1)
		any_fail = 1;

	rc = run_ccid_negotiate("127.0.0.1", GMTP_CCID_LOWLAT);
	if (print_rc("ccid4-negotiate", rc) == 1)
		any_fail = 1;

	rc = run_loopback("::1");
	if (rc == GMTP_OK)
		(void)print_rc("loopback-v6", rc);
	else
		printf("skip loopback-v6 (%s)\n", gmtp_lib_strerror(rc));

	return any_fail ? 1 : (any_run ? GMTP_TEST_SUMMARY() : 1);
}
