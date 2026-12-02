/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * test_relayd.c - unit and integration tests for gmtp-relayd (#65).
 *
 *   test_relayd                    every default case
 *   test_relayd format             OpenMetrics / JSON text
 *   test_relayd config             configuration file parser
 *   test_relayd topology           sender -> relayd -> 2 receivers + /metrics
 *   test_relayd control            REGISTER / ELECT_REQUEST / CLOSE
 *   test_relayd gateway            native<->UDP translation + inject
 */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif

#include "gmtp_test.h"
#include "gmtp/relayd.h"
#include "gmtp/libgmtp.h"
#include "gmtp/proto.h"
#include "gmtp/wire.h"
#include "gmtp_udp.h"
#include "gmtp_hal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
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
	DWORD rc = WaitForSingleObject(id, 20000);

	CloseHandle(id);
	return rc == WAIT_OBJECT_0 ? 0 : -1;
}
static void gmtp_sleep_ms(int ms)
{
	Sleep((DWORD)ms);
}
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>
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

struct recv_ctx {
	const char *host;
	uint16_t port;
	uint8_t flowname[GMTP_LIB_FLOWNAME_LEN];
	int ready;
	int recvd;
	int err;
	char buf[256];
#ifdef _WIN32
	CRITICAL_SECTION mu;
#else
	pthread_mutex_t mu;
#endif
};

static void ctx_init(struct recv_ctx *c)
{
#ifdef _WIN32
	InitializeCriticalSection(&c->mu);
#else
	pthread_mutex_init(&c->mu, 0);
#endif
}
static void ctx_destroy(struct recv_ctx *c)
{
#ifdef _WIN32
	DeleteCriticalSection(&c->mu);
#else
	pthread_mutex_destroy(&c->mu);
#endif
}
static void ctx_lock(struct recv_ctx *c)
{
#ifdef _WIN32
	EnterCriticalSection(&c->mu);
#else
	pthread_mutex_lock(&c->mu);
#endif
}
static void ctx_unlock(struct recv_ctx *c)
{
#ifdef _WIN32
	LeaveCriticalSection(&c->mu);
#else
	pthread_mutex_unlock(&c->mu);
#endif
}

static void *receiver_fn(void *arg)
{
	struct recv_ctx *c = (struct recv_ctx *)arg;
	gmtp_socket *s;
	int rc, n;
	char tmp[256];

	s = gmtp_socket_new(0);
	if (!s) {
		ctx_lock(c);
		c->err = GMTP_ENOMEM;
		c->ready = 1;
		ctx_unlock(c);
		return 0;
	}
	rc = gmtp_setsockopt(s, GMTP_SO_FLOWNAME, c->flowname,
			     GMTP_LIB_FLOWNAME_LEN);
	if (rc == GMTP_OK)
		rc = gmtp_bind(s, c->host, 0);
	if (rc == GMTP_OK)
		rc = gmtp_set_recv_timeout(s, 8000);
	ctx_lock(c);
	c->ready = 1;
	ctx_unlock(c);
	if (rc == GMTP_OK)
		rc = gmtp_connect(s, c->host, c->port);
	if (rc == GMTP_OK) {
		n = gmtp_recv(s, tmp, sizeof(tmp) - 1);
		if (n < 0)
			rc = n;
		else {
			tmp[n] = 0;
			ctx_lock(c);
			memcpy(c->buf, tmp, (size_t)n + 1);
			c->recvd = n;
			ctx_unlock(c);
		}
	}
	gmtp_socket_free(s);
	ctx_lock(c);
	if (rc < 0)
		c->err = rc;
	ctx_unlock(c);
	return 0;
}

static void *relay_fn(void *arg)
{
	(void)relayd_run((struct relayd *)arg);
	return 0;
}

static int http_get(const char *host, uint16_t port, const char *path,
		    char *out, size_t cap)
{
#ifdef _WIN32
	SOCKET fd;
	struct sockaddr_in sa;
	char req[256];
	int n, used = 0;
	char buf[4096];
	char *body;

	fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (fd == INVALID_SOCKET)
		return GMTP_EIO;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(port);
	inet_pton(AF_INET, host, &sa.sin_addr);
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
		closesocket(fd);
		return GMTP_EIO;
	}
	n = snprintf(req, sizeof(req),
		     "GET %s HTTP/1.0\r\nHost: %s\r\n\r\n", path, host);
	if (send(fd, req, n, 0) < 0) {
		closesocket(fd);
		return GMTP_EIO;
	}
	while (used < (int)sizeof(buf) - 1) {
		n = recv(fd, buf + used, (int)sizeof(buf) - 1 - used, 0);
		if (n <= 0)
			break;
		used += n;
	}
	buf[used] = 0;
	closesocket(fd);
	body = strstr(buf, "\r\n\r\n");
	if (!body)
		return GMTP_EPROTO;
	body += 4;
	snprintf(out, cap, "%s", body);
	return GMTP_OK;
#else
	int fd, n, used = 0;
	struct sockaddr_in sa;
	char req[256], buf[4096];
	char *body;

	fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (fd < 0)
		return GMTP_EIO;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(port);
	inet_pton(AF_INET, host, &sa.sin_addr);
	if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
		close(fd);
		return GMTP_EIO;
	}
	n = snprintf(req, sizeof(req),
		     "GET %s HTTP/1.0\r\nHost: %s\r\n\r\n", path, host);
	if (send(fd, req, (size_t)n, 0) < 0) {
		close(fd);
		return GMTP_EIO;
	}
	while (used < (int)sizeof(buf) - 1) {
		n = (int)recv(fd, buf + used, sizeof(buf) - 1 - (size_t)used, 0);
		if (n <= 0)
			break;
		used += n;
	}
	buf[used] = 0;
	close(fd);
	body = strstr(buf, "\r\n\r\n");
	if (!body)
		return GMTP_EPROTO;
	body += 4;
	snprintf(out, cap, "%s", body);
	return GMTP_OK;
#endif
}

static int start_relay(struct relayd **out, gmtp_tid *tid, uint16_t *lport,
		       uint16_t *mport)
{
	struct relayd_config cfg;
	struct relayd *r;
	int i;

	relayd_config_default(&cfg);
	snprintf(cfg.listen_host, sizeof(cfg.listen_host), "127.0.0.1");
	cfg.listen_port = 0;
	snprintf(cfg.metrics_host, sizeof(cfg.metrics_host), "127.0.0.1");
	cfg.metrics_port = 0;
	cfg.log_level = RELAYD_LOG_ERROR;
	r = relayd_new(&cfg);
	if (!r)
		return GMTP_ENOMEM;
	if (relayd_start(r) != GMTP_OK) {
		relayd_free(r);
		return GMTP_EADDRNOTAVAIL;
	}
	*lport = relayd_listen_port(r);
	*mport = relayd_metrics_port(r);
	if (*lport == 0) {
		relayd_free(r);
		return GMTP_EADDRNOTAVAIL;
	}
	if (gmtp_thread_start(tid, relay_fn, r) != 0) {
		relayd_request_stop(r);
		relayd_free(r);
		return GMTP_EIO;
	}
	for (i = 0; i < 50 && relayd_metrics_port(r) == 0; i++)
		gmtp_sleep_ms(10);
	*mport = relayd_metrics_port(r);
	*out = r;
	return GMTP_OK;
}

static void stop_relay(struct relayd *r, gmtp_tid tid)
{
	if (r)
		relayd_request_stop(r);
	(void)gmtp_thread_join(tid);
	if (r)
		relayd_free(r);
}

GMTP_TEST(test_format)
{
	struct relayd_metrics m;
	char buf[2048];
	int n;

	memset(&m, 0, sizeof(m));
	m.trunk_copies_in = 3;
	m.fanout_copies_out = 6;
	m.bandwidth_saved_bytes_total = 300;
	m.active_flows = 1;
	m.active_receivers = 2;
	m.join_latency_ms_last = 4;
	m.packet_loss_total = 0;
	m.continuity_ratio = 1.0;
	n = relayd_format_metrics(&m, buf, sizeof(buf), 0);
	GMTP_CHECK(n > 0);
	GMTP_CHECK(strstr(buf, "gmtp_trunk_copies_in 3") != 0);
	GMTP_CHECK(strstr(buf, "gmtp_fanout_copies_out 6") != 0);
	GMTP_CHECK(strstr(buf, "gmtp_bandwidth_saved_bytes_total 300") != 0);
	GMTP_CHECK(strstr(buf, "gmtp_active_flows 1") != 0);
	GMTP_CHECK(strstr(buf, "gmtp_active_receivers 2") != 0);
	GMTP_CHECK(strstr(buf, "gmtp_join_latency_ms 4") != 0);
	GMTP_CHECK(strstr(buf, "gmtp_packet_loss_total 0") != 0);
	GMTP_CHECK(strstr(buf, "gmtp_continuity_ratio") != 0);
	GMTP_CHECK(strstr(buf, "gmtp_cc_floor_excluded_total") != 0);
	GMTP_CHECK(strstr(buf, "gmtp_cc_l4s_classic_detected") != 0);
	GMTP_CHECK(strstr(buf, "gmtp_cc_events_total") != 0);
	GMTP_CHECK(strstr(buf, "# EOF") != 0);
	n = relayd_format_metrics(&m, buf, sizeof(buf), 1);
	GMTP_CHECK(n > 0);
	GMTP_CHECK(strstr(buf, "\"gmtp_trunk_copies_in\":3") != 0);
	GMTP_CHECK(strstr(buf, "\"gmtp_active_receivers\":2") != 0);
}

GMTP_TEST(test_config)
{
	struct relayd_config c;
	FILE *f;
	const char *path = "relayd-test.conf";

	f = fopen(path, "w");
	GMTP_CHECK(f != 0);
	if (!f)
		return;
	fputs("listen 127.0.0.1:61231\n", f);
	fputs("metrics 127.0.0.1:9101\n", f);
	fputs("gateway 100\n", f);
	fputs("allow-peer 127.0.0.1\n", f);
	fputs("allow-flow a0a1a2a3a4a5a6a7a8a9aaabacadaeaf\n", f);
	fputs("log-level debug\n", f);
	fputs("cc.up.prefer 0 1\n", f);
	fputs("cc.down.prefer 0\n", f);
	fputs("cc.allowed 0 1 2 3 4\n", f);
	fputs("cc.ecn off\n", f);
	fputs("cc.params rate_min=10000\n", f);
	fclose(f);
	GMTP_CHECK_EQ_U(relayd_config_load(&c, path), GMTP_OK);
	GMTP_CHECK_EQ_U(c.listen_port, 61231);
	GMTP_CHECK_EQ_U(c.metrics_port, 9101);
	GMTP_CHECK_EQ_U(c.gateway_iana, 1);
	GMTP_CHECK_EQ_U(c.gateway_experimental, 0);
	GMTP_CHECK_EQ_U(c.n_allow_peer, 1);
	GMTP_CHECK_EQ_U(c.n_allow_flow, 1);
	GMTP_CHECK_EQ_U(c.allow_flow[0][0], 0xa0);
	GMTP_CHECK_EQ_U(c.log_level, RELAYD_LOG_DEBUG);
	GMTP_CHECK_EQ_U(c.n_cc_up_prefer, 2);
	GMTP_CHECK_EQ_U(c.cc_up_prefer[0], 0);
	GMTP_CHECK_EQ_U(c.cc_up_prefer[1], 1);
	GMTP_CHECK_EQ_U(c.n_cc_allowed, 5);
	GMTP_CHECK_EQ_U(c.cc_ecn, 0);
	remove(path);
}

static int run_topology(void)
{
	struct relayd *r = 0;
	gmtp_tid rtid, t1, t2;
	uint16_t lport = 0, mport = 0;
	struct recv_ctx a, b;
	gmtp_socket *s;
	uint8_t flow[GMTP_LIB_FLOWNAME_LEN];
	const char *msg = "hello-relayd-fanout";
	char metrics[4096], json[4096];
	struct relayd_metrics snap;
	int rc, i, recvd_ok;

	memset(flow, 0xb1, sizeof(flow));
	if (gmtp_lib_init() != GMTP_OK)
		return GMTP_EIO;
	rc = start_relay(&r, &rtid, &lport, &mport);
	if (rc != GMTP_OK) {
		gmtp_lib_shutdown();
		return rc;
	}
	memset(&a, 0, sizeof(a));
	memset(&b, 0, sizeof(b));
	a.host = b.host = "127.0.0.1";
	a.port = b.port = lport;
	memcpy(a.flowname, flow, sizeof(flow));
	memcpy(b.flowname, flow, sizeof(flow));
	ctx_init(&a);
	ctx_init(&b);
	if (gmtp_thread_start(&t1, receiver_fn, &a) != 0 ||
	    gmtp_thread_start(&t2, receiver_fn, &b) != 0) {
		stop_relay(r, rtid);
		ctx_destroy(&a);
		ctx_destroy(&b);
		gmtp_lib_shutdown();
		return GMTP_EIO;
	}
	for (i = 0; i < 200; i++) {
		int ready;

		ctx_lock(&a);
		ready = a.ready;
		ctx_unlock(&a);
		ctx_lock(&b);
		ready = ready && b.ready;
		ctx_unlock(&b);
		if (ready)
			break;
		gmtp_sleep_ms(10);
	}
	/* Give both clients time to finish REQUEST / REQUESTNOTIFY. */
	gmtp_sleep_ms(200);
	s = gmtp_socket_new(0);
	if (!s) {
		stop_relay(r, rtid);
		(void)gmtp_thread_join(t1);
		(void)gmtp_thread_join(t2);
		ctx_destroy(&a);
		ctx_destroy(&b);
		gmtp_lib_shutdown();
		return GMTP_ENOMEM;
	}
	(void)gmtp_setsockopt(s, GMTP_SO_FLOWNAME, flow, sizeof(flow));
	rc = gmtp_bind(s, "127.0.0.1", 0);
	if (rc == GMTP_OK)
		rc = gmtp_set_recv_timeout(s, 3000);
	if (rc == GMTP_OK)
		rc = gmtp_connect(s, "127.0.0.1", lport);
	if (rc == GMTP_OK) {
		rc = gmtp_send(s, msg, strlen(msg));
		if (rc > 0)
			rc = GMTP_OK;
	}
	gmtp_socket_free(s);
	for (i = 0; i < 300; i++) {
		ctx_lock(&a);
		ctx_lock(&b);
		recvd_ok = (a.recvd == (int)strlen(msg) &&
			    b.recvd == (int)strlen(msg) &&
			    strcmp(a.buf, msg) == 0 &&
			    strcmp(b.buf, msg) == 0);
		ctx_unlock(&b);
		ctx_unlock(&a);
		if (recvd_ok)
			break;
		gmtp_sleep_ms(10);
	}
	if (mport) {
		if (http_get("127.0.0.1", mport, "/metrics", metrics,
			     sizeof(metrics)) == GMTP_OK) {
			if (!strstr(metrics, "gmtp_trunk_copies_in") ||
			    !strstr(metrics, "gmtp_fanout_copies_out") ||
			    !strstr(metrics, "gmtp_bandwidth_saved_bytes_total") ||
			    !strstr(metrics, "gmtp_active_flows") ||
			    !strstr(metrics, "gmtp_active_receivers") ||
			    !strstr(metrics, "gmtp_join_latency_ms") ||
			    !strstr(metrics, "gmtp_packet_loss_total") ||
			    !strstr(metrics, "gmtp_continuity_ratio") ||
			    !strstr(metrics, "# EOF"))
				rc = GMTP_EPROTO;
		} else if (rc == GMTP_OK) {
			rc = GMTP_EIO;
		}
		if (rc == GMTP_OK &&
		    http_get("127.0.0.1", mport, "/metrics.json", json,
			     sizeof(json)) == GMTP_OK) {
			if (!strstr(json, "gmtp_active_receivers"))
				rc = GMTP_EPROTO;
		}
	}
	if (relayd_metrics_snapshot(r, &snap) == GMTP_OK && rc == GMTP_OK) {
		if (snap.trunk_copies_in < 1 || snap.fanout_copies_out < 2 ||
		    snap.active_flows < 1 || snap.active_receivers < 2)
			rc = GMTP_EPROTO;
	}
	if (!recvd_ok && rc == GMTP_OK)
		rc = GMTP_EPROTO;
	stop_relay(r, rtid);
	(void)gmtp_thread_join(t1);
	(void)gmtp_thread_join(t2);
	ctx_destroy(&a);
	ctx_destroy(&b);
	gmtp_lib_shutdown();
	return recvd_ok && rc == GMTP_OK ? GMTP_OK : (rc == GMTP_OK ? GMTP_EPROTO : rc);
}

#ifdef _WIN32
static int raw_send_udp(const char *host, uint16_t port, const uint8_t *buf,
			size_t len)
{
	SOCKET fd;
	struct sockaddr_in sa;
	int n;

	fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (fd == INVALID_SOCKET)
		return GMTP_EIO;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(port);
	inet_pton(AF_INET, host, &sa.sin_addr);
	n = sendto(fd, (const char *)buf, (int)len, 0, (struct sockaddr *)&sa,
		   sizeof(sa));
	closesocket(fd);
	return n < 0 ? GMTP_EIO : GMTP_OK;
}
#else
static int raw_send_udp(const char *host, uint16_t port, const uint8_t *buf,
			size_t len)
{
	int fd;
	struct sockaddr_in sa;
	ssize_t n;

	fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (fd < 0)
		return GMTP_EIO;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(port);
	inet_pton(AF_INET, host, &sa.sin_addr);
	n = sendto(fd, buf, len, 0, (struct sockaddr *)&sa, sizeof(sa));
	close(fd);
	return n < 0 ? GMTP_EIO : GMTP_OK;
}
#endif

static size_t build_ctrl(uint8_t type, const uint8_t *flow, uint16_t sport,
			 uint16_t dport, uint8_t *out, size_t cap)
{
	struct gmtp_wire_pkt p;
	uint8_t inner[128];
	size_t n;

	memset(&p, 0, sizeof(p));
	p.hdr.version = GMTP_WIRE_VERSION;
	p.hdr.type = type;
	p.hdr.sport = sport;
	p.hdr.dport = dport;
	p.hdr.seq = 1;
	memcpy(p.hdr.flowname, flow, GMTP_WIRE_FLOWNAME_LEN);
	p.hdr.hdrlen = (uint16_t)gmtp_wire_min_hdrlen(type);
	if (type == GMTP_WIRE_ELECT_REQUEST)
		p.v.elect_req.max_nclients = 6;
	n = gmtp_wire_build(&p, inner, sizeof(inner));
	if (n == 0)
		return 0;
	return gmtp_udp_build(0, GMTP_UDP_PROFILE_1, 0, 0, inner, n, out, cap);
}

static int run_control(void)
{
	struct relayd *r = 0;
	gmtp_tid tid;
	uint16_t lport = 0, mport = 0;
	uint8_t flow[16], dgram[256];
	size_t n;
	struct relayd_metrics snap;
	int rc, i;

	memset(flow, 0xc2, sizeof(flow));
	rc = start_relay(&r, &tid, &lport, &mport);
	if (rc != GMTP_OK)
		return rc;
	n = build_ctrl(GMTP_WIRE_REGISTER, flow, 49200, 2000, dgram,
		       sizeof(dgram));
	if (n == 0)
		rc = GMTP_EINVAL;
	if (rc == GMTP_OK)
		rc = raw_send_udp("127.0.0.1", lport, dgram, n);
	n = build_ctrl(GMTP_WIRE_ELECT_REQUEST, flow, 49201, 2000, dgram,
		       sizeof(dgram));
	if (n && rc == GMTP_OK)
		rc = raw_send_udp("127.0.0.1", lport, dgram, n);
	for (i = 0; i < 50; i++) {
		(void)relayd_metrics_snapshot(r, &snap);
		if (snap.active_flows >= 1)
			break;
		gmtp_sleep_ms(20);
	}
	if (rc == GMTP_OK && snap.active_flows < 1)
		rc = GMTP_EPROTO;
	n = build_ctrl(GMTP_WIRE_CLOSE, flow, 49200, 2000, dgram, sizeof(dgram));
	if (n && rc == GMTP_OK)
		rc = raw_send_udp("127.0.0.1", lport, dgram, n);
	gmtp_sleep_ms(100);
	stop_relay(r, tid);
	return rc;
}

GMTP_TEST(test_gateway_translate)
{
	struct gmtp_wire_pkt p;
	uint8_t inner[64], udp[128], back[64];
	size_t ninner, nudp = 0, nback = 0;
	uint8_t orig[4] = {192, 0, 2, 1};

	memset(&p, 0, sizeof(p));
	p.hdr.version = 0; /* native version-0, gateway rewrites to 1 */
	p.hdr.type = GMTP_WIRE_DATA;
	p.hdr.sport = 2000;
	p.hdr.dport = 49200;
	p.hdr.seq = 7;
	memset(p.hdr.flowname, 0xd3, sizeof(p.hdr.flowname));
	p.hdr.hdrlen = (uint16_t)gmtp_wire_min_hdrlen(GMTP_WIRE_DATA);
	ninner = gmtp_wire_build(&p, inner, sizeof(inner));
	GMTP_CHECK(ninner > 0);
	inner[0] = (uint8_t)((inner[0] & 0xfcu) | 0); /* force version 0 */
	GMTP_CHECK_EQ_U(relayd_gateway_native_to_udp(inner, ninner, 4, orig,
						     GMTP_IPPROTO_IANA, udp,
						     sizeof(udp), &nudp),
			GMTP_OK);
	GMTP_CHECK(nudp > ninner);
	GMTP_CHECK_EQ_U(udp[0], 0x0e);
	GMTP_CHECK_EQ_U(udp[1], 0x47);
	GMTP_CHECK_EQ_U(relayd_gateway_udp_to_native(udp, nudp, back,
						     sizeof(back), &nback),
			GMTP_OK);
	GMTP_CHECK_EQ_U(nback, ninner);
	GMTP_CHECK_EQ_U(back[0] & 0x3u, 1); /* version rewritten */
}

static int run_inject(void)
{
	struct relayd *r = 0;
	gmtp_tid rtid, tid;
	uint16_t lport = 0, mport = 0;
	struct recv_ctx c;
	uint8_t flow[16], inner[128];
	struct gmtp_wire_pkt p;
	size_t ninner;
	const char *msg = "native-payload";
	uint8_t src[4] = {127, 0, 0, 1};
	int rc, i, recvd_ok = 0;

	memset(flow, 0xe4, sizeof(flow));
	if (gmtp_lib_init() != GMTP_OK)
		return GMTP_EIO;
	rc = start_relay(&r, &rtid, &lport, &mport);
	if (rc != GMTP_OK) {
		gmtp_lib_shutdown();
		return rc;
	}
	memset(&c, 0, sizeof(c));
	c.host = "127.0.0.1";
	c.port = lport;
	memcpy(c.flowname, flow, sizeof(flow));
	ctx_init(&c);
	if (gmtp_thread_start(&tid, receiver_fn, &c) != 0) {
		stop_relay(r, rtid);
		ctx_destroy(&c);
		gmtp_lib_shutdown();
		return GMTP_EIO;
	}
	for (i = 0; i < 200; i++) {
		ctx_lock(&c);
		rc = c.ready ? GMTP_OK : GMTP_EAGAIN;
		ctx_unlock(&c);
		if (rc == GMTP_OK)
			break;
		gmtp_sleep_ms(10);
	}
	gmtp_sleep_ms(200);
	memset(&p, 0, sizeof(p));
	p.hdr.version = GMTP_WIRE_VERSION;
	p.hdr.type = GMTP_WIRE_DATA;
	p.hdr.sport = 2000;
	p.hdr.dport = 49200;
	p.hdr.seq = 1;
	memcpy(p.hdr.flowname, flow, sizeof(flow));
	p.hdr.hdrlen = (uint16_t)gmtp_wire_min_hdrlen(GMTP_WIRE_DATA);
	ninner = gmtp_wire_build(&p, inner, sizeof(inner));
	if (ninner == 0)
		rc = GMTP_EINVAL;
	else {
		memcpy(inner + ninner, msg, strlen(msg));
		ninner += strlen(msg);
		rc = relayd_inject_native(r, 4, src, GMTP_IPPROTO_IANA, inner,
					  ninner);
	}
	for (i = 0; i < 300; i++) {
		ctx_lock(&c);
		recvd_ok = (c.recvd == (int)strlen(msg) &&
			    strcmp(c.buf, msg) == 0);
		ctx_unlock(&c);
		if (recvd_ok)
			break;
		gmtp_sleep_ms(10);
	}
	stop_relay(r, rtid);
	(void)gmtp_thread_join(tid);
	ctx_destroy(&c);
	gmtp_lib_shutdown();
	return recvd_ok && rc == GMTP_OK ? GMTP_OK : GMTP_EPROTO;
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

int main(int argc, char **argv)
{
	const char *name = (argc > 1) ? argv[1] : "all";
	int rc = 0;

	if (strcmp(name, "format") == 0) {
		GMTP_RUN(test_format);
		return GMTP_TEST_SUMMARY();
	}
	if (strcmp(name, "config") == 0) {
		GMTP_RUN(test_config);
		return GMTP_TEST_SUMMARY();
	}
	if (strcmp(name, "gateway") == 0) {
		GMTP_RUN(test_gateway_translate);
		return GMTP_TEST_SUMMARY();
	}
	if (strcmp(name, "topology") == 0)
		return print_rc(name, run_topology());
	if (strcmp(name, "control") == 0)
		return print_rc(name, run_control());
	if (strcmp(name, "inject") == 0)
		return print_rc(name, run_inject());
	if (strcmp(name, "all") == 0) {
		GMTP_RUN(test_format);
		GMTP_RUN(test_config);
		GMTP_RUN(test_gateway_translate);
		rc = GMTP_TEST_SUMMARY();
		if (rc)
			return rc;
		rc = print_rc("topology", run_topology());
		if (rc && rc != GMTP_TEST_SKIP_CODE)
			return rc;
		rc = print_rc("control", run_control());
		if (rc && rc != GMTP_TEST_SKIP_CODE)
			return rc;
		rc = print_rc("inject", run_inject());
		return (rc == GMTP_TEST_SKIP_CODE) ? 0 : rc;
	}
	fprintf(stderr, "usage: test_relayd [all|format|config|topology|"
			"control|gateway|inject]\n");
	return 2;
}
