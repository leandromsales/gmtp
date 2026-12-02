/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * libgmtp.c - socket-like GMTP-over-UDP Profile 1 API (#64).
 */
#include "gmtp/libgmtp.h"
#include "gmtp/wire.h"
#include "gmtp/addr.h"
#include "gmtp_udp.h"
#include "os_udp.h"
#include "loop_priv.h"

#include <stdlib.h>
#include <string.h>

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

int gmtp_lib_init(void)
{
	return gmtp_os_global_init();
}

void gmtp_lib_shutdown(void)
{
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
	return s;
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
			    uint8_t *inner, size_t cap, size_t *out_len)
{
	struct gmtp_wire_pkt p;
	size_t n;

	if (len + 40 > cap)
		return GMTP_EMSGSIZE;
	memset(&p, 0, sizeof(p));
	p.hdr.version = GMTP_WIRE_VERSION;
	p.hdr.type = GMTP_WIRE_DATA;
	p.hdr.sport = s->gmtp_sport;
	p.hdr.dport = s->gmtp_dport;
	p.hdr.seq = s->seq;
	p.hdr.transm_r = 125000;
	memcpy(p.hdr.flowname, s->flowname, GMTP_LIB_FLOWNAME_LEN);
	p.hdr.hdrlen = (uint16_t)gmtp_wire_min_hdrlen(GMTP_WIRE_DATA);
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
		s->connected = 1;
		s->got_notify = 1;
		if (pkt.inner.hdr.sport)
			s->gmtp_dport = pkt.inner.hdr.sport;
		s->remote = *from;
		s->remote_udp = port;
		return GMTP_OK;
	}
	if (pkt.inner.hdr.type == GMTP_WIRE_DATA ||
	    pkt.inner.hdr.type == GMTP_WIRE_DATAACK) {
		off = pkt.inner.payload_off;
		if (off == 0)
			off = gmtp_wire_min_hdrlen(pkt.inner.hdr.type);
		if (pkt.shim.inner_off + off > len)
			return GMTP_EPROTO;
		plen = pkt.inner.payload_len;
		if (plen == 0 && pkt.shim.inner_len > off)
			plen = pkt.shim.inner_len - off;
		return queue_payload(s, buf + pkt.shim.inner_off + off, plen,
				     from, port);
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

void gmtp_socket_on_readable(gmtp_socket *s)
{
	(void)pump_once(s);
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
	uint8_t inner[64], opts[32];
	size_t ni, no = 0;
	int rc;

	if (!s || !host)
		return GMTP_EINVAL;
	rc = gmtp_os_resolve(host, port, 0, &s->remote, &s->remote_udp);
	if (rc != GMTP_OK)
		return rc;
	rc = ensure_bound(s);
	if (rc != GMTP_OK)
		return rc;
	if (s->unicast) {
		opts[0] = GMTP_UDP_OPT_UNICAST;
		opts[1] = 2;
		opts[2] = 0;
		opts[3] = 0;
		no = 4;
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
	c->seq = pe->seq + 1;
	rc = build_inner_reqnotify(c, pe, inner, sizeof(inner), &ni);
	if (rc == GMTP_OK)
		(void)send_shim(c, 0, 0, inner, ni, &c->remote, c->remote_udp);
	pe->used = 0;
	return c;
}

int gmtp_send(gmtp_socket *s, const void *buf, size_t len)
{
	uint8_t inner[2048];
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
	rc = build_inner_data(s, buf, len, inner, sizeof(inner), &ni);
	if (rc != GMTP_OK)
		return rc;
	rc = send_shim(s, 0, 0, inner, ni, &s->remote, s->remote_udp);
	if (rc < 0)
		return rc;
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
