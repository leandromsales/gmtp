/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * libgmtp.c - socket-like GMTP-over-UDP Profile 1 API (#64).
 */
#include "gmtp/libgmtp.h"
#include "gmtp/wire.h"
#include "gmtp/addr.h"
#include "gmtp/cc.h"
#include "gmtp/core.h"
#include "gmtp_udp.h"
#include "os_udp.h"
#include "loop_priv.h"

#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
# include <windows.h>
#else
# include <pthread.h>
#endif


#define GMTP_LIB_RX_MAX          16
#define GMTP_LIB_RX_SIZE         2048
#define GMTP_LIB_DEFAULT_MSS     1152
#define GMTP_LIB_DEFAULT_SPORT   49200
#define GMTP_LIB_DEFAULT_DPORT   2000
#define GMTP_LIB_PEND_MAX        16

struct gmtp_rx_item {
	uint8_t used;
	uint16_t len;
	struct gmtp_hal_addr from;
	uint16_t from_port;
	uint8_t data[GMTP_LIB_RX_SIZE];
};

struct gmtp_pend {
	uint8_t used;
	uint8_t flowname[GMTP_LIB_FLOWNAME_LEN];
	struct gmtp_hal_addr addr;
	uint16_t udp_port;
	uint16_t gmtp_sport;
	uint16_t gmtp_dport;
	uint32_t seq;
	uint8_t offer[32];
	uint8_t offer_len;
};

struct gmtp_socket {
	gmtp_loop *loop;
	gmtp_os_udp *udp;
	int *udp_refs;
	int own_loop;
	int shared_udp;
	int listening;
	int connected;
	int nonblock;
	int got_notify;
	int recv_timeout_ms; /* -1 = block forever */
	uint8_t family_pref;
	uint8_t flowname[GMTP_LIB_FLOWNAME_LEN];
	uint8_t has_flowname;
	uint8_t unicast;
	uint8_t cc_locked;
	uint8_t cc_confirmed;
	uint8_t cc_strict;
	uint8_t ccid;
	uint8_t n_ccid_pref;
	uint8_t ccid_pref[8];
	uint8_t cc_ecn;
	struct gmtp_cc_params cc_params;
	struct gmtp_cc_leg_state cc_leg;
	uint8_t cc_leg_ready;
	uint64_t media_rate;
	uint64_t max_tx_rate;
	uint64_t next_tx_ns;
	uint64_t cc_timer_due_ns;
	uint32_t last_rx_seq;
	uint32_t last_rx_tstamp;
	struct gmtp_hal_addr local;
	struct gmtp_hal_addr remote;
	uint16_t local_udp;
	uint16_t remote_udp;
	uint16_t gmtp_sport;
	uint16_t gmtp_dport;
	uint32_t seq;
	struct gmtp_lib_endpoint relay;
	uint8_t has_relay;
	gmtp_socket *share_root;
	gmtp_socket *share_next;
	struct gmtp_rx_item rx[GMTP_LIB_RX_MAX];
	struct gmtp_pend pend[GMTP_LIB_PEND_MAX];
};

static const char *const gmtp_err_names[] = {
	"ok",
	"out of memory",
	"invalid argument",
	"try again",
	"no buffer space",
	"message too long",
	"not connected",
	"connection refused",
	"connection reset",
	"timed out",
	"protocol error",
	"not supported",
	"address not available",
	"host unreachable",
	"busy",
	"not found",
	"already exists",
	"i/o error"
};


static struct gmtp_core *lib_core;
static int lib_atexit_done;

#ifdef _WIN32
static CRITICAL_SECTION lib_core_mu;
static int lib_core_mu_inited;

static void lib_core_mu_init(void)
{
	if (!lib_core_mu_inited) {
		InitializeCriticalSection(&lib_core_mu);
		lib_core_mu_inited = 1;
	}
}
#else
static pthread_mutex_t lib_core_mu = PTHREAD_MUTEX_INITIALIZER;

static void lib_core_mu_init(void)
{
}
#endif

static void lib_core_lock(void)
{
	lib_core_mu_init();
#ifdef _WIN32
	EnterCriticalSection(&lib_core_mu);
#else
	pthread_mutex_lock(&lib_core_mu);
#endif
}

static void lib_core_unlock(void)
{
#ifdef _WIN32
	LeaveCriticalSection(&lib_core_mu);
#else
	pthread_mutex_unlock(&lib_core_mu);
#endif
}

static void lib_core_dtor(void)
{
	lib_core_lock();
	if (lib_core) {
		gmtp_core_destroy(lib_core);
		lib_core = 0;
	}
	lib_core_unlock();
}

static struct gmtp_core *lib_get_core(void)
{
	lib_core_lock();
	if (!lib_core)
		(void)gmtp_core_create(0, &lib_core);
	lib_core_unlock();
	return lib_core;
}


static int cc_is_locked(const gmtp_socket *s)
{
	return s->cc_locked || s->listening || s->connected;
}

static int apply_pref(gmtp_socket *s, const uint8_t *pref, uint8_t n, int strict)
{
	uint8_t tmp[8];
	uint8_t m = n;
	unsigned i;
	struct gmtp_core *core = lib_get_core();

	if (!s || (n && !pref))
		return GMTP_EINVAL;
	if (n > 8)
		return GMTP_EINVAL;
	if (n)
		memcpy(tmp, pref, n);
	if (gmtp_cc_pref_prepare(tmp, &m, strict) != GMTP_OK)
		return GMTP_EINVAL;
	for (i = 0; i < m; i++) {
		if (!gmtp_cc_find(core, tmp[i]))
			return GMTP_ENOENT;
		if (!gmtp_cc_allowed(core, tmp[i]))
			return GMTP_ENOTSUP;
	}
	memcpy(s->ccid_pref, tmp, m);
	s->n_ccid_pref = m;
	s->cc_strict = strict ? 1 : 0;
	s->ccid = tmp[0];
	return GMTP_OK;
}

static void socket_cc_defaults(gmtp_socket *s)
{
	uint8_t pref[1] = { 0 };

	gmtp_cc_params_init(&s->cc_params);
	s->ccid = 0;
	s->n_ccid_pref = 0;
	s->cc_strict = 0;
	s->cc_ecn = 0;
	s->cc_locked = 0;
	s->cc_confirmed = 0;
	s->cc_leg_ready = 0;
	s->media_rate = 0;
	s->max_tx_rate = 0;
	(void)apply_pref(s, pref, 1, 0);
}

static void cc_arm_timer(gmtp_socket *s, uint64_t now_ns)
{
	uint64_t due;

	if (!s || !s->cc_leg_ready || s->cc_leg.ctx.role != GMTP_CC_ROLE_TX) {
		if (s)
			s->cc_timer_due_ns = 0;
		return;
	}
	due = gmtp_cc_leg_next_timer_ns(&s->cc_leg, now_ns);
	if (due > now_ns)
		s->cc_timer_due_ns = due;
	else
		s->cc_timer_due_ns = now_ns + 1000000000ull;
}

static void cc_tick_timer(gmtp_socket *s, uint64_t now_ns)
{
	if (!s || !s->cc_leg_ready || s->cc_leg.ctx.role != GMTP_CC_ROLE_TX)
		return;
	if (!s->cc_timer_due_ns) {
		cc_arm_timer(s, now_ns);
		return;
	}
	if (now_ns < s->cc_timer_due_ns)
		return;
	gmtp_cc_leg_timer(&s->cc_leg, now_ns);
	cc_arm_timer(s, now_ns);
}

static int ensure_cc_leg(gmtp_socket *s, uint8_t role)
{
	struct gmtp_cc_params params;
	uint64_t now_ns;
	int rc;

	if (s->cc_leg_ready)
		return GMTP_OK;
	params = s->cc_params;
	if (params.rate_min == 0 && s->media_rate != 0)
		params.rate_min = gmtp_cc_div64(s->media_rate, 4);
	now_ns = gmtp_hal_now_ns();
	rc = gmtp_cc_leg_init(&s->cc_leg, lib_get_core(), s->ccid, &params,
			      GMTP_CC_LEG_UNICAST, role, now_ns);
	if (rc != GMTP_OK)
		return rc;
	gmtp_cc_leg_set_pref(&s->cc_leg, s->ccid_pref, s->n_ccid_pref, s->cc_strict);
	gmtp_cc_leg_set_rates(&s->cc_leg, s->media_rate, s->max_tx_rate, 0, 0);
	gmtp_cc_leg_set_ecn_cap(&s->cc_leg, s->cc_ecn != 0);
	s->cc_leg_ready = 1;
	cc_arm_timer(s, now_ns);
	return GMTP_OK;
}

static int extract_cc_opt(const struct gmtp_udp_pkt *pkt, uint8_t *el, size_t cap,
			  size_t *out_len)
{
	unsigned i;

	if (!pkt)
		return GMTP_ENOENT;
	for (i = 0; i < pkt->shim.nopts; i++) {
		const struct gmtp_udp_opt *o = &pkt->shim.opts[i];
		const uint8_t *elems;
		size_t elen;
		int pr;

		if (o->type != GMTP_UDP_OPT_CC)
			continue;
		pr = gmtp_cc_wire_parse_udp_opt(o->val, o->val_len, &elems, &elen);
		if (pr < 0 || !elems || !elen)
			return GMTP_EINVAL;
		if (elen > cap)
			return GMTP_ENOBUFS;
		memcpy(el, elems, elen);
		if (out_len)
			*out_len = elen;
		return GMTP_OK;
	}
	return GMTP_ENOENT;
}

int gmtp_lib_init(void)
{
	int rc = gmtp_os_global_init();

	if (rc != GMTP_OK)
		return rc;
	if (!lib_atexit_done) {
		(void)atexit(lib_core_dtor);
		lib_atexit_done = 1;
	}
	(void)lib_get_core();
	return GMTP_OK;
}

void gmtp_lib_shutdown(void)
{
	lib_core_dtor();
	gmtp_os_global_shutdown();
}

void gmtp_lib_version(int *major, int *minor, int *patch)
{
	if (major)
		*major = GMTP_LIB_VERSION_MAJOR;
	if (minor)
		*minor = GMTP_LIB_VERSION_MINOR;
	if (patch)
		*patch = GMTP_LIB_VERSION_PATCH;
}

const char *gmtp_lib_version_string(void)
{
	return "0.1.0";
}

const char *gmtp_lib_strerror(int err)
{
	unsigned idx;

	if (err > 0)
		return "ok";
	idx = (unsigned)(-err);
	if (idx >= sizeof(gmtp_err_names) / sizeof(gmtp_err_names[0]))
		return "unknown error";
	return gmtp_err_names[idx];
}

static void default_flowname(uint8_t out[GMTP_LIB_FLOWNAME_LEN])
{
	unsigned i;

	for (i = 0; i < GMTP_LIB_FLOWNAME_LEN; i++)
		out[i] = (uint8_t)(0xa0 + i);
}

static void udp_ref_attach(gmtp_socket *s, gmtp_os_udp *udp, int *refs)
{
	s->udp = udp;
	s->udp_refs = refs;
}

static int udp_ref_new(gmtp_socket *s, gmtp_os_udp *udp)
{
	int *refs = (int *)malloc(sizeof(*refs));

	if (!refs) {
		gmtp_os_udp_close(udp);
		return GMTP_ENOMEM;
	}
	*refs = 1;
	udp_ref_attach(s, udp, refs);
	s->shared_udp = 0;
	return GMTP_OK;
}

static void udp_ref_release(gmtp_socket *s)
{
	if (!s->udp_refs)
		return;
	if (--(*s->udp_refs) == 0) {
		gmtp_os_udp_close(s->udp);
		free(s->udp_refs);
	}
	s->udp = 0;
	s->udp_refs = 0;
	s->shared_udp = 0;
}

static void share_unlink(gmtp_socket *s)
{
	gmtp_socket *root, *p, *next;

	root = s->share_root ? s->share_root : s;
	if (root == s) {
		/* Listener closed first: the next child becomes the root. */
		next = s->share_next;
		if (next) {
			next->share_root = 0;
			for (p = next->share_next; p; p = p->share_next)
				p->share_root = next;
		}
		s->share_next = 0;
		return;
	}
	p = root;
	while (p->share_next) {
		if (p->share_next == s) {
			p->share_next = s->share_next;
			break;
		}
		p = p->share_next;
	}
	s->share_next = 0;
	s->share_root = 0;
}

gmtp_socket *gmtp_socket_new(gmtp_loop *loop)
{
	gmtp_socket *s;

	if (gmtp_lib_init() != GMTP_OK)
		return 0;
	s = (gmtp_socket *)calloc(1, sizeof(*s));
	if (!s)
		return 0;
	s->gmtp_sport = GMTP_LIB_DEFAULT_SPORT;
	s->gmtp_dport = GMTP_LIB_DEFAULT_DPORT;
	s->seq = 1;
	s->recv_timeout_ms = -1;
	default_flowname(s->flowname);
	s->has_flowname = 1;
	if (!loop) {
		s->loop = gmtp_loop_new();
		s->own_loop = 1;
	} else {
		s->loop = loop;
		gmtp_loop_retain(s->loop);
	}
	if (s->loop)
		gmtp_loop_register(s->loop, s);
	socket_cc_defaults(s);
	return s;
}

void gmtp_session_config_init(gmtp_session_config_t *cfg)
{
	if (!cfg)
		return;
	memset(cfg, 0, sizeof(*cfg));
	cfg->struct_size = (uint32_t)sizeof(*cfg);
	cfg->version = GMTP_SESSION_CONFIG_VERSION;
}

static int apply_session_config(gmtp_socket *s, const gmtp_session_config_t *cfg)
{
	const uint8_t *extra;
	size_t known = sizeof(gmtp_session_config_t);
	size_t i;
	int rc;

	if (!cfg)
		return GMTP_OK;
	if (cfg->struct_size < known)
		return GMTP_EINVAL;
	if (cfg->version != GMTP_SESSION_CONFIG_VERSION)
		return GMTP_EINVAL;
	extra = (const uint8_t *)cfg + known;
	for (i = 0; i < cfg->struct_size - known; i++)
		if (extra[i] != 0)
			return GMTP_EINVAL;
	for (i = 0; i < sizeof(cfg->reserved); i++)
		if (cfg->reserved[i] != 0)
			return GMTP_EINVAL;
	if (cfg->ecn > 2)
		return GMTP_EINVAL;
	s->cc_ecn = cfg->ecn;
	s->media_rate = cfg->media_rate;
	s->max_tx_rate = cfg->max_tx_rate;
	if (cfg->cc_params)
		s->cc_params = *cfg->cc_params;
	if (cfg->ecn)
		s->cc_params.ecn = cfg->ecn;
	if (cfg->n_ccid_pref)
		rc = apply_pref(s, cfg->ccid_pref, cfg->n_ccid_pref, cfg->strict);
	else
		rc = apply_pref(s, (const uint8_t *)"\x00", 1, cfg->strict);
	return rc;
}

gmtp_socket *gmtp_socket_new_with_config(gmtp_loop *loop,
					 const gmtp_session_config_t *cfg,
					 int *err)
{
	gmtp_socket *s = gmtp_socket_new(loop);
	int rc;

	if (!s) {
		if (err)
			*err = GMTP_ENOMEM;
		return 0;
	}
	rc = apply_session_config(s, cfg);
	if (rc != GMTP_OK) {
		gmtp_socket_free(s);
		if (err)
			*err = rc;
		return 0;
	}
	if (err)
		*err = GMTP_OK;
	return s;
}

int gmtp_socket_get_ccid(const gmtp_socket *s)
{
	if (!s || !s->cc_confirmed)
		return GMTP_ENOTCONN;
	return (int)s->ccid;
}

int gmtp_socket_get_cc_info(const gmtp_socket *s, struct gmtp_cc_metrics *out)
{
	if (!s || !out)
		return GMTP_EINVAL;
	if (!s->cc_confirmed)
		return GMTP_ENOTCONN;
	if (s->cc_leg_ready)
		gmtp_cc_leg_get_metrics(&s->cc_leg, out);
	else {
		memset(out, 0, sizeof(*out));
		out->ccid = s->ccid;
	}
	return GMTP_OK;
}

void gmtp_socket_free(gmtp_socket *s)
{
	if (!s)
		return;
	share_unlink(s);
	if (s->loop) {
		gmtp_loop_unregister(s->loop, s);
		gmtp_loop_release(s->loop);
		s->loop = 0;
	}
	if (s->cc_leg_ready)
		gmtp_cc_leg_destroy(&s->cc_leg);
	udp_ref_release(s);
	free(s);
}

intptr_t gmtp_socket_os_handle(const gmtp_socket *s)
{
	return s && s->udp ? gmtp_os_udp_handle(s->udp) : (intptr_t)-1;
}

static int ensure_udp(gmtp_socket *s, uint8_t family)
{
	gmtp_os_udp *udp;
	int rc;

	if (s->udp)
		return GMTP_OK;
	rc = gmtp_os_udp_open(&udp, family);
	if (rc != GMTP_OK)
		return rc;
	s->family_pref = family ? family : GMTP_HAL_AF_INET6;
	rc = udp_ref_new(s, udp);
	if (rc != GMTP_OK)
		return rc;
	if (s->nonblock) {
		rc = gmtp_os_udp_set_nonblock(s->udp, 1);
		if (rc != GMTP_OK)
			return rc;
	}
	if (s->recv_timeout_ms >= 0) {
		rc = gmtp_os_udp_set_recv_timeout(s->udp, s->recv_timeout_ms);
		if (rc != GMTP_OK)
			return rc;
	}
	return GMTP_OK;
}

static int ensure_bound(gmtp_socket *s)
{
	int rc;

	if (s->local_udp != 0)
		return GMTP_OK;
	rc = ensure_udp(s, 0);
	if (rc != GMTP_OK)
		return rc;
	rc = gmtp_os_udp_bind(s->udp, 0, 0);
	if (rc != GMTP_OK)
		return rc;
	return gmtp_os_udp_local(s->udp, &s->local, &s->local_udp);
}

static int build_inner_data(gmtp_socket *s, const void *buf, size_t len,
			    uint64_t now_ns, uint8_t *inner, size_t cap,
			    size_t *out_len)
{
	struct gmtp_wire_pkt p;
	uint32_t tr = 125000;
	size_t n;

	if (len + 40 > cap)
		return GMTP_EMSGSIZE;
	if (s->cc_leg_ready) {
		uint32_t leg_tr = gmtp_cc_leg_transm_r(&s->cc_leg);

		if (leg_tr)
			tr = leg_tr;
	}
	memset(&p, 0, sizeof(p));
	p.hdr.version = GMTP_WIRE_VERSION;
	p.hdr.type = GMTP_WIRE_DATA;
	p.hdr.sport = s->gmtp_sport;
	p.hdr.dport = s->gmtp_dport;
	p.hdr.seq = s->seq;
	p.hdr.transm_r = tr;
	memcpy(p.hdr.flowname, s->flowname, GMTP_LIB_FLOWNAME_LEN);
	p.hdr.hdrlen = (uint16_t)gmtp_wire_min_hdrlen(GMTP_WIRE_DATA);
	p.v.data.tstamp = (uint32_t)gmtp_cc_div64(now_ns, 1000000u);
	n = gmtp_wire_build(&p, inner, cap);
	if (n == 0)
		return GMTP_EINVAL;
	if (n + len > cap)
		return GMTP_EMSGSIZE;
	if (len)
		memcpy(inner + n, buf, len);
	*out_len = n + len;
	return GMTP_OK;
}

static int build_inner_request(gmtp_socket *s, uint8_t *inner, size_t cap,
			       size_t *out_len)
{
	struct gmtp_wire_pkt p;
	size_t n;

	memset(&p, 0, sizeof(p));
	p.hdr.version = GMTP_WIRE_VERSION;
	p.hdr.type = GMTP_WIRE_REQUEST;
	p.hdr.sport = s->gmtp_sport;
	p.hdr.dport = s->gmtp_dport;
	p.hdr.seq = s->seq;
	p.hdr.transm_r = 125000;
	memcpy(p.hdr.flowname, s->flowname, GMTP_LIB_FLOWNAME_LEN);
	p.hdr.hdrlen = (uint16_t)gmtp_wire_min_hdrlen(GMTP_WIRE_REQUEST);
	n = gmtp_wire_build(&p, inner, cap);
	if (n == 0)
		return GMTP_EINVAL;
	*out_len = n;
	return GMTP_OK;
}

static int build_inner_reqnotify(gmtp_socket *s, const struct gmtp_pend *pe,
				 uint8_t *inner, size_t cap, size_t *out_len)
{
	struct gmtp_wire_pkt p;
	size_t n;

	memset(&p, 0, sizeof(p));
	p.hdr.version = GMTP_WIRE_VERSION;
	p.hdr.type = GMTP_WIRE_REQUESTNOTIFY;
	p.hdr.sport = pe->gmtp_dport;
	p.hdr.dport = pe->gmtp_sport;
	p.hdr.seq = pe->seq;
	memcpy(p.hdr.flowname, pe->flowname, GMTP_LIB_FLOWNAME_LEN);
	p.hdr.hdrlen = (uint16_t)gmtp_wire_min_hdrlen(GMTP_WIRE_REQUESTNOTIFY);
	/* Unicast tree: mcst_addr = 0.0.0.0, mcst_port = 0 (spec 8.4). */
	n = gmtp_wire_build(&p, inner, cap);
	if (n == 0)
		return GMTP_EINVAL;
	(void)s;
	*out_len = n;
	return GMTP_OK;
}

static int send_shim(gmtp_socket *s, const uint8_t *opts, size_t opts_len,
		     const uint8_t *inner, size_t inner_len,
		     const struct gmtp_hal_addr *to, uint16_t to_port)
{
	uint8_t dgram[2048];
	size_t nd;
	int n;

	nd = gmtp_udp_build(0, GMTP_UDP_PROFILE_1, opts, opts_len,
			    inner, inner_len, dgram, sizeof(dgram));
	if (nd == 0)
		return GMTP_EINVAL;
	n = gmtp_os_udp_sendto(s->udp, dgram, nd, to, to_port);
	return n;
}

static int build_inner_feedback(gmtp_socket *s, uint32_t seq,
				uint32_t orig_tstamp, uint32_t transm_r,
				uint8_t *inner, size_t cap, size_t *out_len)
{
	struct gmtp_wire_pkt p;
	size_t n;

	memset(&p, 0, sizeof(p));
	p.hdr.version = GMTP_WIRE_VERSION;
	p.hdr.type = GMTP_WIRE_FEEDBACK;
	p.hdr.sport = s->gmtp_sport;
	p.hdr.dport = s->gmtp_dport;
	p.hdr.seq = seq;
	p.hdr.transm_r = transm_r;
	memcpy(p.hdr.flowname, s->flowname, GMTP_LIB_FLOWNAME_LEN);
	p.hdr.hdrlen = (uint16_t)gmtp_wire_min_hdrlen(GMTP_WIRE_FEEDBACK);
	p.v.feedback.orig_tstamp = orig_tstamp;
	p.v.feedback.nclients = 1;
	n = gmtp_wire_build(&p, inner, cap);
	if (n == 0)
		return GMTP_EINVAL;
	*out_len = n;
	return GMTP_OK;
}

static void send_cc_feedback(gmtp_socket *s, const struct gmtp_hal_addr *to,
			     uint16_t to_port, uint64_t now_ns)
{
	struct gmtp_cc_fb fb;
	uint8_t inner[128], fbel[64], opts[80];
	size_t ni = 0, no = 0;
	uint32_t tr;

	if (!s || !s->udp || !s->cc_leg_ready)
		return;
	if (gmtp_cc_leg_build_fb(&s->cc_leg, &fb, now_ns) != GMTP_OK)
		return;
	tr = gmtp_cc_leg_transm_r(&s->cc_leg);
	if (!tr)
		tr = fb.legacy_rate;
	if (build_inner_feedback(s, s->last_rx_seq, s->last_rx_tstamp, tr,
				 inner, sizeof(inner), &ni) != GMTP_OK)
		return;
	if (s->cc_leg.selected_ccid != GMTP_CCID_LEGACY) {
		int fn = gmtp_cc_wire_build_feedback(&fb, fbel, sizeof(fbel));

		if (fn > 0) {
			int cn = gmtp_cc_wire_build_udp_opt(fbel, (size_t)fn,
							    opts, sizeof(opts));

			if (cn > 0)
				no = gmtp_udp_opt_pad(opts, (size_t)cn,
						      sizeof(opts));
		}
	}
	(void)send_shim(s, no ? opts : 0, no, inner, ni, to, to_port);
}

int gmtp_bind(gmtp_socket *s, const char *host, uint16_t port)
{
	struct gmtp_hal_addr addr;
	uint16_t p = port;
	uint8_t fam;
	int rc;

	if (!s)
		return GMTP_EINVAL;
	rc = gmtp_os_resolve(host, port, 0, &addr, &p);
	if (rc != GMTP_OK)
		return rc;
	fam = addr.family;
	udp_ref_release(s);
	rc = ensure_udp(s, fam);
	if (rc != GMTP_OK)
		return rc;
	rc = gmtp_os_udp_bind(s->udp, (host && host[0] && strcmp(host, "*") != 0)
				      ? &addr : 0, port);
	if (rc != GMTP_OK)
		return rc;
	return gmtp_os_udp_local(s->udp, &s->local, &s->local_udp);
}

static struct gmtp_pend *pend_find_free(gmtp_socket *s)
{
	unsigned i;

	for (i = 0; i < GMTP_LIB_PEND_MAX; i++) {
		if (!s->pend[i].used)
			return &s->pend[i];
	}
	return 0;
}

static struct gmtp_pend *pend_add(gmtp_socket *s, const struct gmtp_udp_pkt *pkt,
				  const struct gmtp_hal_addr *from, uint16_t port)
{
	unsigned i;
	struct gmtp_pend *pe;

	for (i = 0; i < GMTP_LIB_PEND_MAX; i++) {
		if (s->pend[i].used &&
		    gmtp_addr_eq(&s->pend[i].addr, from) &&
		    s->pend[i].udp_port == port &&
		    memcmp(s->pend[i].flowname, pkt->inner.hdr.flowname,
			   GMTP_LIB_FLOWNAME_LEN) == 0)
			return &s->pend[i];
	}
	pe = pend_find_free(s);
	if (!pe)
		return 0;
	memset(pe, 0, sizeof(*pe));
	pe->used = 1;
	memcpy(pe->flowname, pkt->inner.hdr.flowname, GMTP_LIB_FLOWNAME_LEN);
	pe->addr = *from;
	pe->udp_port = port;
	pe->gmtp_sport = pkt->inner.hdr.sport;
	pe->gmtp_dport = pkt->inner.hdr.dport;
	pe->seq = pkt->inner.hdr.seq;
	{
		size_t ol = 0;

		if (extract_cc_opt(pkt, pe->offer, sizeof(pe->offer), &ol) == GMTP_OK)
			pe->offer_len = (uint8_t)ol;
	}
	return pe;
}

static int queue_payload(gmtp_socket *s, const uint8_t *p, size_t len,
			 const struct gmtp_hal_addr *from, uint16_t port)
{
	unsigned i;

	if (len > GMTP_LIB_RX_SIZE)
		return GMTP_EMSGSIZE;
	for (i = 0; i < GMTP_LIB_RX_MAX; i++) {
		if (!s->rx[i].used) {
			s->rx[i].used = 1;
			s->rx[i].len = (uint16_t)len;
			s->rx[i].from = *from;
			s->rx[i].from_port = port;
			if (len)
				memcpy(s->rx[i].data, p, len);
			return GMTP_OK;
		}
	}
	return GMTP_ENOBUFS;
}

static gmtp_socket *share_root_of(gmtp_socket *s)
{
	return (s->share_root) ? s->share_root : s;
}

static int same_peer(const gmtp_socket *s, const struct gmtp_hal_addr *from,
		     uint16_t port)
{
	return s->connected && s->remote_udp == port &&
	       gmtp_addr_eq(&s->remote, from);
}

static int process_datagram(gmtp_socket *s, const uint8_t *buf, size_t len,
			    const struct gmtp_hal_addr *from, uint16_t port)
{
	struct gmtp_udp_pkt pkt;
	enum gmtp_udp_rule r;
	size_t off, plen;

	r = gmtp_udp_receive(buf, len, 0, &pkt);
	if (r != GMTP_UDP_OK || !pkt.has_inner)
		return GMTP_EPROTO;
	if (pkt.inner.hdr.type == GMTP_WIRE_REQUEST && s->listening) {
		if (!pend_add(s, &pkt, from, port))
			return GMTP_ENOBUFS;
		return GMTP_OK;
	}
	if (s->has_flowname &&
	    memcmp(pkt.inner.hdr.flowname, s->flowname,
		   GMTP_LIB_FLOWNAME_LEN) != 0)
		return GMTP_OK;
	if (pkt.inner.hdr.type == GMTP_WIRE_REQUESTNOTIFY) {
		uint8_t el[40];
		size_t elen = 0;
		int cr;

		s->connected = 1;
		s->got_notify = 1;
		s->cc_locked = 1;
		if (pkt.inner.hdr.sport)
			s->gmtp_dport = pkt.inner.hdr.sport;
		s->remote = *from;
		s->remote_udp = port;
		if (ensure_cc_leg(s, GMTP_CC_ROLE_RX) == GMTP_OK) {
			cr = extract_cc_opt(&pkt, el, sizeof(el), &elen);
			if (cr == GMTP_OK)
				(void)gmtp_cc_leg_on_select(&s->cc_leg, el, elen, 0);
			else
				gmtp_cc_leg_udp_no_select(&s->cc_leg);
			s->ccid = s->cc_leg.selected_ccid;
			s->cc_confirmed = 1;
		} else {
			s->ccid = 0;
			s->cc_confirmed = 1;
		}
		return GMTP_OK;
	}
	if (pkt.inner.hdr.type == GMTP_WIRE_DATA ||
	    pkt.inner.hdr.type == GMTP_WIRE_DATAACK) {
		uint64_t now_ns = gmtp_hal_now_ns();
		uint32_t tstamp_ms = (pkt.inner.hdr.type == GMTP_WIRE_DATA)
			? pkt.inner.v.data.tstamp
			: pkt.inner.v.dataack.tstamp;

		off = pkt.inner.payload_off;
		if (off == 0)
			off = gmtp_wire_min_hdrlen(pkt.inner.hdr.type);
		if (pkt.shim.inner_off + off > len)
			return GMTP_EPROTO;
		plen = pkt.inner.payload_len;
		if (plen == 0 && pkt.shim.inner_len > off)
			plen = pkt.shim.inner_len - off;
		if (s->cc_leg_ready && s->cc_leg.ctx.role == GMTP_CC_ROLE_RX) {
			s->last_rx_seq = pkt.inner.hdr.seq;
			s->last_rx_tstamp = tstamp_ms;
			gmtp_cc_leg_data(&s->cc_leg, pkt.inner.hdr.seq,
					 tstamp_ms, (uint32_t)plen, 0, now_ns);
			if (gmtp_cc_leg_fb_due(&s->cc_leg, now_ns))
				send_cc_feedback(s, from, port, now_ns);
		}
		return queue_payload(s, buf + pkt.shim.inner_off + off, plen,
				     from, port);
	}
	if (pkt.inner.hdr.type == GMTP_WIRE_ACK ||
	    pkt.inner.hdr.type == GMTP_WIRE_FEEDBACK) {
		if (s->cc_leg_ready && s->cc_leg.ctx.role == GMTP_CC_ROLE_TX) {
			uint64_t now_ns = gmtp_hal_now_ns();
			uint8_t el[80];
			size_t elen = 0;
			struct gmtp_cc_fb fb;
			int has_fb = 0;

			if (extract_cc_opt(&pkt, el, sizeof(el), &elen) == GMTP_OK) {
				const uint8_t *fbel = 0;
				size_t fblen = 0;

				if (gmtp_cc_wire_find(el, elen, GMTP_CC_EL_FEEDBACK,
						      &fbel, &fblen) > 0 &&
				    gmtp_cc_wire_parse_feedback(fbel, fblen, &fb) > 0)
					has_fb = 1;
			}
			gmtp_cc_leg_on_ack_feedback(&s->cc_leg,
						    has_fb ? &fb : 0,
						    pkt.inner.hdr.transm_r,
						    now_ns);
			s->ccid = s->cc_leg.selected_ccid;
			cc_arm_timer(s, now_ns);
		}
		return GMTP_OK;
	}
	return GMTP_OK;
}

static int dispatch_datagram(gmtp_socket *owner, const uint8_t *buf, size_t len,
			     const struct gmtp_hal_addr *from, uint16_t port)
{
	struct gmtp_udp_pkt pkt;
	enum gmtp_udp_rule r;
	gmtp_socket *root, *c;

	r = gmtp_udp_receive(buf, len, 0, &pkt);
	if (r != GMTP_UDP_OK || !pkt.has_inner)
		return GMTP_EPROTO;
	root = share_root_of(owner);
	if (pkt.inner.hdr.type == GMTP_WIRE_REQUEST && root->listening)
		return process_datagram(root, buf, len, from, port);
	for (c = root->share_next; c; c = c->share_next) {
		if (same_peer(c, from, port))
			return process_datagram(c, buf, len, from, port);
	}
	return process_datagram(owner, buf, len, from, port);
}

static int pump_once(gmtp_socket *s)
{
	uint8_t buf[2048];
	size_t n = 0;
	struct gmtp_hal_addr from;
	uint16_t port = 0;
	int rc;

	if (!s || !s->udp)
		return GMTP_ENOTCONN;
	/* Linux returns EAGAIN when SO_RCVTIMEO fires, so wait with
	 * poll/WSAPoll and surface a real GMTP_ETIMEDOUT. */
	if (!s->nonblock && s->recv_timeout_ms >= 0) {
		rc = gmtp_os_udp_wait_read(s->udp, s->recv_timeout_ms);
		if (rc != GMTP_OK)
			return rc;
	}
	rc = gmtp_os_udp_recvfrom(s->udp, buf, sizeof(buf), &n, &from, &port);
	if (rc < 0)
		return rc;
	return dispatch_datagram(s, buf, n, &from, port);
}

static void drain_rx_nonblock(gmtp_socket *s, unsigned max_pkts)
{
	uint8_t buf[2048];
	size_t n = 0;
	struct gmtp_hal_addr from;
	uint16_t port = 0;
	unsigned i;

	if (!s || !s->udp)
		return;
	for (i = 0; i < max_pkts; i++) {
		int rc = gmtp_os_udp_wait_read(s->udp, 0);

		if (rc != GMTP_OK)
			break;
		rc = gmtp_os_udp_recvfrom(s->udp, buf, sizeof(buf), &n,
					  &from, &port);
		if (rc < 0)
			break;
		(void)dispatch_datagram(s, buf, n, &from, port);
	}
}

void gmtp_socket_on_readable(gmtp_socket *s)
{
	(void)pump_once(s);
}

void gmtp_socket_on_timer(gmtp_socket *s)
{
	if (!s)
		return;
	cc_tick_timer(s, gmtp_hal_now_ns());
}

static struct gmtp_pend *pend_first(gmtp_socket *s)
{
	unsigned i;

	for (i = 0; i < GMTP_LIB_PEND_MAX; i++) {
		if (s->pend[i].used)
			return &s->pend[i];
	}
	return 0;
}

int gmtp_connect(gmtp_socket *s, const char *host, uint16_t port)
{
	uint8_t inner[64], opts[64], offer[32], ccopt[48];
	size_t ni, no = 0;
	int rc, on, cn;

	if (!s || !host)
		return GMTP_EINVAL;
	rc = gmtp_os_resolve(host, port, 0, &s->remote, &s->remote_udp);
	if (rc != GMTP_OK)
		return rc;
	rc = ensure_bound(s);
	if (rc != GMTP_OK)
		return rc;
	s->cc_locked = 1;
	if (s->unicast) {
		opts[0] = GMTP_UDP_OPT_UNICAST;
		opts[1] = 2;
		opts[2] = 0;
		opts[3] = 0;
		no = 4;
	}
	if (ensure_cc_leg(s, GMTP_CC_ROLE_RX) == GMTP_OK) {
		on = gmtp_cc_leg_build_offer(&s->cc_leg, offer, sizeof(offer));
		if (on > 0) {
			cn = gmtp_cc_wire_build_udp_opt(offer, (size_t)on,
							ccopt, sizeof(ccopt));
			if (cn > 0 && no + (size_t)cn <= sizeof(opts)) {
				memcpy(opts + no, ccopt, (size_t)cn);
				no += (size_t)cn;
				no = gmtp_udp_opt_pad(opts, no, sizeof(opts));
			}
		}
	}
	rc = build_inner_request(s, inner, sizeof(inner), &ni);
	if (rc != GMTP_OK)
		return rc;
	s->got_notify = 0;
	s->connected = 0;
	rc = send_shim(s, no ? opts : 0, no, inner, ni, &s->remote, s->remote_udp);
	if (rc < 0)
		return rc;
	s->seq++;
	if (s->nonblock)
		return GMTP_OK;
	for (;;) {
		rc = pump_once(s);
		if (rc == GMTP_ETIMEDOUT)
			return GMTP_ETIMEDOUT;
		if (rc < 0 && rc != GMTP_EAGAIN && rc != GMTP_EPROTO)
			return rc;
		if (s->got_notify)
			return GMTP_OK;
	}
}

int gmtp_listen(gmtp_socket *s, int backlog)
{
	int rc;

	(void)backlog;
	if (!s)
		return GMTP_EINVAL;
	rc = ensure_bound(s);
	if (rc != GMTP_OK)
		return rc;
	s->listening = 1;
	s->cc_locked = 1;
	s->has_flowname = 0;
	return GMTP_OK;
}

gmtp_socket *gmtp_accept(gmtp_socket *s)
{
	struct gmtp_pend *pe;
	gmtp_socket *c;
	uint8_t inner[128];
	size_t ni;
	int rc;

	if (!s || !s->listening)
		return 0;
	pe = pend_first(s);
	while (!pe) {
		if (s->nonblock) {
			rc = pump_once(s);
			if (rc < 0)
				return 0;
		} else {
			rc = pump_once(s);
			if (rc < 0)
				return 0;
		}
		pe = pend_first(s);
		if (!pe && s->nonblock)
			return 0;
	}
	c = gmtp_socket_new(s->loop);
	if (!c)
		return 0;
	c->own_loop = 0;
	if (s->udp_refs)
		(*s->udp_refs)++;
	udp_ref_attach(c, s->udp, s->udp_refs);
	c->shared_udp = 1;
	c->share_root = share_root_of(s);
	c->share_next = s->share_next;
	s->share_next = c;
	c->local = s->local;
	c->local_udp = s->local_udp;
	c->remote = pe->addr;
	c->remote_udp = pe->udp_port;
	memcpy(c->flowname, pe->flowname, GMTP_LIB_FLOWNAME_LEN);
	c->has_flowname = 1;
	c->gmtp_sport = pe->gmtp_dport;
	c->gmtp_dport = pe->gmtp_sport;
	c->connected = 1;
	c->cc_locked = 1;
	c->seq = pe->seq + 1;
	c->ccid = s->ccid;
	c->n_ccid_pref = s->n_ccid_pref;
	memcpy(c->ccid_pref, s->ccid_pref, sizeof(c->ccid_pref));
	c->cc_strict = s->cc_strict;
	c->cc_ecn = s->cc_ecn;
	c->cc_params = s->cc_params;
	c->media_rate = s->media_rate;
	c->max_tx_rate = s->max_tx_rate;
	rc = build_inner_reqnotify(c, pe, inner, sizeof(inner), &ni);
	if (rc == GMTP_OK) {
		uint8_t opts[64], sel[40];
		size_t no = 0;
		int sn, cn;
		uint8_t zeros[16];

		memset(zeros, 0, sizeof(zeros));
		if (ensure_cc_leg(c, GMTP_CC_ROLE_TX) == GMTP_OK &&
		    pe->offer_len) {
			sn = gmtp_cc_leg_on_offer(&c->cc_leg, pe->offer,
						  pe->offer_len, zeros,
						  sel, sizeof(sel));
			if (sn > 0) {
				cn = gmtp_cc_wire_build_udp_opt(sel, (size_t)sn,
								opts, sizeof(opts));
				if (cn > 0)
					no = gmtp_udp_opt_pad(opts, (size_t)cn,
							      sizeof(opts));
			}
		}
		if (!pe->offer_len && ensure_cc_leg(c, GMTP_CC_ROLE_TX) == GMTP_OK)
			gmtp_cc_leg_udp_no_select(&c->cc_leg);
		c->ccid = c->cc_leg_ready ? c->cc_leg.selected_ccid : s->ccid;
		c->cc_confirmed = 1;
		(void)send_shim(c, no ? opts : 0, no, inner, ni,
				&c->remote, c->remote_udp);
	}
	pe->used = 0;
	return c;
}

int gmtp_send(gmtp_socket *s, const void *buf, size_t len)
{
	uint8_t inner[2048];
	uint64_t now_ns;
	size_t ni;
	int rc;

	if (!s || (!buf && len))
		return GMTP_EINVAL;
	if (!s->connected && !s->remote_udp)
		return GMTP_ENOTCONN;
	if (len > GMTP_LIB_DEFAULT_MSS)
		return GMTP_EMSGSIZE;
	rc = ensure_bound(s);
	if (rc != GMTP_OK)
		return rc;
	drain_rx_nonblock(s, 16);
	now_ns = gmtp_hal_now_ns();
	cc_tick_timer(s, now_ns);
	if (s->cc_leg_ready && s->cc_leg.ctx.role == GMTP_CC_ROLE_TX &&
	    s->cc_leg.neg_state == GMTP_CC_NEG_CONFIRMED &&
	    s->cc_leg.selected_ccid != GMTP_CCID_LEGACY) {
		uint64_t pacing = gmtp_cc_leg_pacing(&s->cc_leg);

		while (pacing > 0 && now_ns < s->next_tx_ns) {
			uint64_t rem_ns, wait_ms;
			int wrc;

			if (s->nonblock)
				return GMTP_EAGAIN;
			rem_ns = s->next_tx_ns - now_ns;
			wait_ms = gmtp_cc_div64(rem_ns + 999999ull, 1000000u);
			if (wait_ms > 50)
				wait_ms = 50;
			wrc = gmtp_os_udp_wait_read(s->udp, (int)wait_ms);
			if (wrc == GMTP_OK)
				drain_rx_nonblock(s, 16);
			else if (wrc != GMTP_ETIMEDOUT)
				break;
			now_ns = gmtp_hal_now_ns();
			pacing = gmtp_cc_leg_pacing(&s->cc_leg);
		}
		if (pacing > 0) {
			if (s->next_tx_ns < now_ns)
				s->next_tx_ns = now_ns;
			s->next_tx_ns += gmtp_cc_div64((uint64_t)len * 1000000000ull,
						       pacing);
		}
	}
	rc = build_inner_data(s, buf, len, now_ns, inner, sizeof(inner), &ni);
	if (rc != GMTP_OK)
		return rc;
	rc = send_shim(s, 0, 0, inner, ni, &s->remote, s->remote_udp);
	if (rc < 0)
		return rc;
	if (s->cc_leg_ready && s->cc_leg.ctx.role == GMTP_CC_ROLE_TX)
		gmtp_cc_leg_sent(&s->cc_leg, (uint32_t)len, 0, now_ns);
	s->seq++;
	return (int)len;
}

static int dequeue(gmtp_socket *s, void *buf, size_t cap)
{
	unsigned i;

	for (i = 0; i < GMTP_LIB_RX_MAX; i++) {
		if (s->rx[i].used) {
			size_t n = s->rx[i].len;

			if (n > cap)
				n = cap;
			if (n && buf)
				memcpy(buf, s->rx[i].data, n);
			s->rx[i].used = 0;
			return (int)n;
		}
	}
	return GMTP_EAGAIN;
}

int gmtp_recv(gmtp_socket *s, void *buf, size_t cap)
{
	int rc;

	if (!s || !buf)
		return GMTP_EINVAL;
	rc = dequeue(s, buf, cap);
	if (rc != GMTP_EAGAIN)
		return rc;
	if (!s->udp)
		return s->nonblock ? GMTP_EAGAIN : GMTP_ENOTCONN;
	if (s->nonblock) {
		rc = pump_once(s);
		if (rc < 0 && rc != GMTP_EPROTO)
			return rc;
		return dequeue(s, buf, cap);
	}
	for (;;) {
		rc = pump_once(s);
		if (rc < 0 && rc != GMTP_EPROTO && rc != GMTP_EAGAIN)
			return rc;
		rc = dequeue(s, buf, cap);
		if (rc != GMTP_EAGAIN)
			return rc;
	}
}

int gmtp_setsockopt(gmtp_socket *s, int opt, const void *val, size_t len)
{
	if (!s || !val)
		return GMTP_EINVAL;
	switch (opt) {
	case GMTP_SO_FLOWNAME:
		if (len < GMTP_LIB_FLOWNAME_LEN)
			return GMTP_EINVAL;
		memcpy(s->flowname, val, GMTP_LIB_FLOWNAME_LEN);
		s->has_flowname = 1;
		return GMTP_OK;
	case GMTP_SO_RELAY:
		if (len < sizeof(struct gmtp_lib_endpoint))
			return GMTP_EINVAL;
		s->relay = *(const struct gmtp_lib_endpoint *)val;
		s->has_relay = 1;
		return GMTP_OK;
	case GMTP_SO_GMTP_SPORT:
		if (len < sizeof(uint16_t))
			return GMTP_EINVAL;
		s->gmtp_sport = *(const uint16_t *)val;
		return GMTP_OK;
	case GMTP_SO_GMTP_DPORT:
		if (len < sizeof(uint16_t))
			return GMTP_EINVAL;
		s->gmtp_dport = *(const uint16_t *)val;
		return GMTP_OK;
	case GMTP_SO_UNICAST:
		if (len < sizeof(int))
			return GMTP_EINVAL;
		s->unicast = *(const int *)val ? 1 : 0;
		return GMTP_OK;
	case GMTP_SO_CCID: {
		int ccid;

		if (cc_is_locked(s))
			return GMTP_EINVAL;
		if (len < sizeof(int))
			return GMTP_EINVAL;
		ccid = *(const int *)val;
		if (ccid < 0 || ccid > 0xFE)
			return GMTP_EINVAL;
		{
			uint8_t one = (uint8_t)ccid;

			return apply_pref(s, &one, 1, s->cc_strict);
		}
	}
	case GMTP_SO_CCID_PREF_LIST:
		if (cc_is_locked(s))
			return GMTP_EINVAL;
		if (len < 1 || len > 8)
			return GMTP_EINVAL;
		return apply_pref(s, (const uint8_t *)val, (uint8_t)len,
				  s->cc_strict);
	case GMTP_SO_CC_PARAMS: {
		struct gmtp_cc_params_user u;
		struct gmtp_cc_params p;
		int rc;

		if (cc_is_locked(s))
			return GMTP_EINVAL;
		if (len < sizeof(u))
			return GMTP_EINVAL;
		memcpy(&u, val, sizeof(u));
		rc = gmtp_cc_params_from_user(&p, &u);
		if (rc != GMTP_OK)
			return rc;
		s->cc_params = p;
		return GMTP_OK;
	}
	default:
		return GMTP_ENOTSUP;
	}
}

int gmtp_getsockopt(gmtp_socket *s, int opt, void *val, size_t *len)
{
	if (!s || !val || !len)
		return GMTP_EINVAL;
	switch (opt) {
	case GMTP_SO_FLOWNAME:
		if (*len < GMTP_LIB_FLOWNAME_LEN)
			return GMTP_EINVAL;
		memcpy(val, s->flowname, GMTP_LIB_FLOWNAME_LEN);
		*len = GMTP_LIB_FLOWNAME_LEN;
		return GMTP_OK;
	case GMTP_SO_RELAY:
		if (*len < sizeof(struct gmtp_lib_endpoint))
			return GMTP_EINVAL;
		*(struct gmtp_lib_endpoint *)val = s->relay;
		*len = sizeof(struct gmtp_lib_endpoint);
		return GMTP_OK;
	case GMTP_SO_CUR_MSS: {
		uint32_t mss = GMTP_LIB_DEFAULT_MSS;

		if (*len < sizeof(mss))
			return GMTP_EINVAL;
		memcpy(val, &mss, sizeof(mss));
		*len = sizeof(mss);
		return GMTP_OK;
	}
	case GMTP_SO_GMTP_SPORT:
		if (*len < sizeof(uint16_t))
			return GMTP_EINVAL;
		*(uint16_t *)val = s->gmtp_sport;
		*len = sizeof(uint16_t);
		return GMTP_OK;
	case GMTP_SO_GMTP_DPORT:
		if (*len < sizeof(uint16_t))
			return GMTP_EINVAL;
		*(uint16_t *)val = s->gmtp_dport;
		*len = sizeof(uint16_t);
		return GMTP_OK;
	case GMTP_SO_UNICAST:
		if (*len < sizeof(int))
			return GMTP_EINVAL;
		*(int *)val = s->unicast;
		*len = sizeof(int);
		return GMTP_OK;
	case GMTP_SO_CCID: {
		int ccid = s->cc_confirmed ? (int)s->ccid : (int)s->ccid_pref[0];

		if (*len < sizeof(int))
			return GMTP_EINVAL;
		*(int *)val = ccid;
		*len = sizeof(int);
		return GMTP_OK;
	}
	case GMTP_SO_CCID_PREF_LIST:
		if (*len < s->n_ccid_pref)
			return GMTP_EINVAL;
		memcpy(val, s->ccid_pref, s->n_ccid_pref);
		*len = s->n_ccid_pref;
		return GMTP_OK;
	case GMTP_SO_CC_PARAMS: {
		struct gmtp_cc_params_user u;

		if (*len < sizeof(u))
			return GMTP_EINVAL;
		gmtp_cc_params_to_user(&s->cc_params, &u);
		memcpy(val, &u, sizeof(u));
		*len = sizeof(u);
		return GMTP_OK;
	}
	default:
		return GMTP_ENOTSUP;
	}
}

int gmtp_join_mcast(gmtp_socket *s, const char *group, uint16_t port,
		    const char *iface)
{
	struct gmtp_hal_addr g;
	uint16_t p = port;
	int rc;

	if (!s || !group)
		return GMTP_EINVAL;
	rc = gmtp_os_resolve(group, port, 0, &g, &p);
	if (rc != GMTP_OK)
		return rc;
	rc = ensure_udp(s, g.family);
	if (rc != GMTP_OK)
		return rc;
	if (s->local_udp == 0) {
		rc = gmtp_os_udp_set_reuse(s->udp, 1);
		if (rc != GMTP_OK)
			return rc;
		rc = gmtp_os_udp_bind(s->udp, 0, port);
		if (rc != GMTP_OK)
			return rc;
		rc = gmtp_os_udp_local(s->udp, &s->local, &s->local_udp);
		if (rc != GMTP_OK)
			return rc;
	}
	return gmtp_os_udp_join_mcast(s->udp, &g, iface);
}

int gmtp_leave_mcast(gmtp_socket *s, const char *group, uint16_t port,
		     const char *iface)
{
	struct gmtp_hal_addr g;
	uint16_t p = port;
	int rc;

	if (!s || !group || !s->udp)
		return GMTP_EINVAL;
	rc = gmtp_os_resolve(group, port, 0, &g, &p);
	if (rc != GMTP_OK)
		return rc;
	return gmtp_os_udp_leave_mcast(s->udp, &g, iface);
}

static void fill_ep(struct gmtp_lib_endpoint *ep, const struct gmtp_hal_addr *a,
		    uint16_t port)
{
	memset(ep, 0, sizeof(*ep));
	ep->family = a->family;
	ep->scope_id = a->scope_id;
	memcpy(ep->addr, a->bytes, 16);
	ep->port = port;
}

int gmtp_getsockname(gmtp_socket *s, struct gmtp_lib_endpoint *ep)
{
	if (!s || !ep)
		return GMTP_EINVAL;
	fill_ep(ep, &s->local, s->local_udp);
	return GMTP_OK;
}

int gmtp_getpeername(gmtp_socket *s, struct gmtp_lib_endpoint *ep)
{
	if (!s || !ep)
		return GMTP_EINVAL;
	if (!s->connected && !s->remote_udp)
		return GMTP_ENOTCONN;
	fill_ep(ep, &s->remote, s->remote_udp);
	return GMTP_OK;
}

int gmtp_set_nonblock(gmtp_socket *s, int nonblock)
{
	if (!s)
		return GMTP_EINVAL;
	s->nonblock = nonblock ? 1 : 0;
	if (!s->udp)
		return GMTP_OK;
	return gmtp_os_udp_set_nonblock(s->udp, s->nonblock);
}

int gmtp_set_recv_timeout(gmtp_socket *s, int timeout_ms)
{
	if (!s)
		return GMTP_EINVAL;
	s->recv_timeout_ms = timeout_ms;
	if (!s->udp)
		return GMTP_OK;
	return gmtp_os_udp_set_recv_timeout(s->udp, timeout_ms);
}
