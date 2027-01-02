/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * Portable GMTP-over-UDP relay daemon (issue #65).
 *
 * Unicast fan-out is the default. A client REQUEST is answered with
 * REQUESTNOTIFY; the first DATA (or a REGISTER) for a flow becomes the
 * trunk and is copied to every other joined receiver. CLOSE tears the
 * flow down. Linux builds may also bridge native IANA GMTP and, if
 * requested, the experimental RFC 3692 protocol number.
 */
#include "gmtp/relayd.h"

#include "gateway.h"
#include "os_net.h"

#include "gmtp/proto.h"
#include "gmtp/relay.h"
#include "gmtp/wire.h"
#include "gmtp_udp.h"
#include "gmtp_hal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RELAYD_HTTP_MAX     4
#define RELAYD_HTTP_BUFSZ   2048
#define RELAYD_PKT_MAX      2048
#define RELAYD_GMTP_PORT    5000

struct relayd_flowx {
	uint8_t used;
	uint8_t flowname[RELAYD_FLOWNAME_LEN];
	int has_trunk;
	int trunk_native;
	uint8_t trunk_proto;
	struct gmtp_hal_addr trunk_addr;
	uint16_t trunk_udp;
	uint16_t trunk_gmtp;
	uint32_t last_seq;
	int has_seq;
	uint64_t first_req_ns;
	int join_recorded;
};

struct relayd {
	struct relayd_config cfg;
	struct gmtp_relay_store store;
	struct relayd_flowx *fx;
	relayd_sock *udp;
	relayd_sock *http_ls;
	relayd_sock *http_c[RELAYD_HTTP_MAX];
	char http_buf[RELAYD_HTTP_MAX][RELAYD_HTTP_BUFSZ];
	size_t http_used[RELAYD_HTTP_MAX];
	struct gmtp_hal_addr local;
	uint16_t local_port;
	uint16_t metrics_port;
	struct gmtp_hal_addr mcast;
	struct gmtp_hal_addr mcast6;
	int has_mcast;
	int has_mcast6;
	struct gmtp_hal_addr upstream;
	uint16_t upstream_port;
	int has_upstream;
	struct relayd_gateway gw;
	struct relayd_metrics m;
	relayd_mutex *mu;
	relayd_flag stop;
	int started;
	uint16_t relay_gmtp_port;
};

static void dlock(struct relayd *r)
{
	if (r && r->mu)
		relayd_mutex_lock(r->mu);
}

static void dunlock(struct relayd *r)
{
	if (r && r->mu)
		relayd_mutex_unlock(r->mu);
}

static void rlog(const struct relayd *r, int level, const char *msg)
{
	static const char *names[] = {"error", "warn", "info", "debug"};

	if (!r || level > r->cfg.log_level)
		return;
	fprintf(stderr, "relayd: %s: %s\n",
		(level >= 0 && level <= 3) ? names[level] : "info", msg);
}

static int parse_peer_token(const char *tok, char *host, size_t host_cap,
			    uint16_t *port, int *has_port)
{
	const char *colon;

	*has_port = 0;
	*port = 0;
	if (!tok || !tok[0])
		return GMTP_EINVAL;
	if (tok[0] == '[') {
		const char *rb = strchr(tok, ']');

		if (!rb)
			return GMTP_EINVAL;
		if ((size_t)(rb - (tok + 1)) >= host_cap)
			return GMTP_EINVAL;
		memcpy(host, tok + 1, (size_t)(rb - (tok + 1)));
		host[rb - (tok + 1)] = 0;
		if (rb[1] == ':') {
			unsigned long p = strtoul(rb + 2, 0, 10);

			if (p > 65535ul)
				return GMTP_EINVAL;
			*port = (uint16_t)p;
			*has_port = 1;
		}
		return GMTP_OK;
	}
	colon = strrchr(tok, ':');
	if (colon && strchr(tok, ':') == colon) {
		size_t n = (size_t)(colon - tok);

		if (n >= host_cap)
			return GMTP_EINVAL;
		memcpy(host, tok, n);
		host[n] = 0;
		{
			unsigned long p = strtoul(colon + 1, 0, 10);

			if (p > 65535ul)
				return GMTP_EINVAL;
			*port = (uint16_t)p;
			*has_port = 1;
		}
		return GMTP_OK;
	}
	snprintf(host, host_cap, "%s", tok);
	return GMTP_OK;
}

static int list_allows_peer(const char table[][64], unsigned n,
			    const struct gmtp_hal_addr *addr, uint16_t port)
{
	char peer[128];
	unsigned i;

	if (n == 0)
		return 1;
	if (relayd_addr_to_string(addr, peer, sizeof(peer)) != GMTP_OK)
		return 0;
	for (i = 0; i < n; i++) {
		char host[128];
		uint16_t p = 0;
		int has_port = 0;

		if (parse_peer_token(table[i], host, sizeof(host), &p,
				     &has_port) != GMTP_OK)
			continue;
		if (strcmp(host, peer) != 0)
			continue;
		if (!has_port || p == port)
			return 1;
	}
	return 0;
}

static int peer_allowed(const struct relayd *r, const struct gmtp_hal_addr *addr,
			uint16_t port)
{
	return list_allows_peer(r->cfg.allow_peer, r->cfg.n_allow_peer, addr,
				port);
}

static int target_allowed(const struct relayd *r,
			  const struct gmtp_hal_addr *addr, uint16_t port)
{
	if (r->cfg.n_allow_target)
		return list_allows_peer(r->cfg.allow_target,
					r->cfg.n_allow_target, addr, port);
	if (r->cfg.n_allow_peer)
		return list_allows_peer(r->cfg.allow_peer, r->cfg.n_allow_peer,
					addr, port);
	return 1;
}

static int flow_allowed(const struct relayd *r, const uint8_t *flowname)
{
	unsigned i;

	if (r->cfg.n_allow_flow == 0)
		return 1;
	for (i = 0; i < r->cfg.n_allow_flow; i++) {
		if (memcmp(r->cfg.allow_flow[i], flowname,
			   RELAYD_FLOWNAME_LEN) == 0)
			return 1;
	}
	return 0;
}

static struct relayd_flowx *flowx_find(struct relayd *r, const uint8_t *flowname)
{
	uint32_t i;

	for (i = 0; i < r->cfg.max_flows; i++)
		if (r->fx[i].used &&
		    memcmp(r->fx[i].flowname, flowname, RELAYD_FLOWNAME_LEN) == 0)
			return &r->fx[i];
	return 0;
}

static struct relayd_flowx *flowx_add(struct relayd *r, const uint8_t *flowname)
{
	struct relayd_flowx *f = flowx_find(r, flowname);
	uint32_t i;

	if (f)
		return f;
	for (i = 0; i < r->cfg.max_flows; i++) {
		if (!r->fx[i].used) {
			memset(&r->fx[i], 0, sizeof(r->fx[i]));
			memcpy(r->fx[i].flowname, flowname, RELAYD_FLOWNAME_LEN);
			r->fx[i].used = 1;
			return &r->fx[i];
		}
	}
	return 0;
}

static int ensure_flow(struct relayd *r, const uint8_t *flowname)
{
	if (!gmtp_relay_flow_lookup(&r->store, flowname)) {
		if (!gmtp_relay_flow_add(&r->store, flowname, r->cfg.relay_id,
					 GMTP_RELAY_DEFAULT_MAX_NCLIENTS))
			return GMTP_ENOBUFS;
	}
	if (!flowx_add(r, flowname))
		return GMTP_ENOBUFS;
	return GMTP_OK;
}

static void refresh_gauges(struct relayd *r)
{
	uint32_t i, receivers = 0;
	struct relayd_flowx *fx;
	uint64_t expected, lost;

	r->m.active_flows = r->store.nflows;
	for (i = 0; i < r->cfg.max_clients; i++) {
		if (!r->store.clients[i].used)
			continue;
		fx = flowx_find(r, r->store.clients[i].flowname);
		if (fx && fx->has_trunk && !fx->trunk_native &&
		    fx->trunk_udp == r->store.clients[i].port &&
		    gmtp_addr_eq(&fx->trunk_addr, &r->store.clients[i].addr))
			continue;
		receivers++;
	}
	r->m.active_receivers = receivers;
	lost = r->m.packet_loss_total;
	expected = r->m.trunk_copies_in + lost;
	r->m.continuity_ratio = (expected == 0)
					? 1.0
					: (double)r->m.trunk_copies_in /
					  (double)expected;
}

static int send_inner(struct relayd *r, const struct gmtp_hal_addr *addr,
		      uint16_t udp_port, const struct gmtp_wire_pkt *p,
		      const uint8_t *payload, size_t plen,
		      int with_origin, uint8_t origin_proto,
		      const struct gmtp_hal_addr *origin)
{
	uint8_t inner[RELAYD_PKT_MAX], dgram[RELAYD_PKT_MAX], opts[32];
	size_t ninner, nd, opts_len = 0;
	int n;

	ninner = gmtp_wire_build(p, inner, sizeof(inner));
	if (ninner == 0)
		return GMTP_EINVAL;
	if (payload && plen) {
		if (ninner + plen > sizeof(inner))
			return GMTP_EMSGSIZE;
		memcpy(inner + ninner, payload, plen);
		ninner += plen;
	}
	if (with_origin && origin) {
		opts_len = gmtp_udp_opt_append_origin(opts, 0, sizeof(opts),
						      origin, origin_proto);
		opts_len = gmtp_udp_opt_pad(opts, opts_len, sizeof(opts));
	}
	nd = gmtp_udp_build(0, GMTP_UDP_PROFILE_1, opts, opts_len, inner,
			    ninner, dgram, sizeof(dgram));
	if (nd == 0)
		return GMTP_EINVAL;
	n = relayd_udp_sendto(r->udp, dgram, nd, addr, udp_port);
	return (n < 0) ? n : GMTP_OK;
}

static void fill_hdr(struct gmtp_wire_pkt *p, uint8_t type, uint16_t sport,
		     uint16_t dport, uint32_t seq, const uint8_t *flowname)
{
	memset(p, 0, sizeof(*p));
	p->hdr.version = GMTP_WIRE_VERSION;
	p->hdr.type = type;
	p->hdr.sport = sport;
	p->hdr.dport = dport;
	p->hdr.seq = seq;
	p->hdr.transm_r = 125000;
	memcpy(p->hdr.flowname, flowname, RELAYD_FLOWNAME_LEN);
	p->hdr.hdrlen = (uint16_t)gmtp_wire_min_hdrlen(type);
}

static int send_register(struct relayd *r, const struct gmtp_hal_addr *addr,
			 uint16_t udp_port, uint16_t dport,
			 const uint8_t *flowname, uint32_t seq)
{
	struct gmtp_wire_pkt p;

	fill_hdr(&p, GMTP_WIRE_REGISTER, r->relay_gmtp_port, dport, seq,
		 flowname);
	memcpy(p.v.reg.relay_id, r->cfg.relay_id, RELAYD_RELAY_ID_LEN);
	return send_inner(r, addr, udp_port, &p, 0, 0, 0, 0, 0);
}

static int maybe_register_upstream(struct relayd *r, struct relayd_flowx *fx,
				   const struct gmtp_hal_addr *target,
				   uint16_t tport, uint16_t dport, uint32_t seq)
{
	if (fx->has_trunk)
		return GMTP_OK;
	if (target && tport) {
		if (!target_allowed(r, target, tport)) {
			rlog(r, RELAYD_LOG_WARN, "TARGET rejected by allow-list");
			return GMTP_ECONNREFUSED;
		}
		return send_register(r, target, tport, dport, fx->flowname, seq);
	}
	if (r->has_upstream)
		return send_register(r, &r->upstream, r->upstream_port, dport,
				     fx->flowname, seq);
	return GMTP_OK;
}

/*
 * Client table stores the UDP port in `port`. The GMTP source port of the
 * peer is kept alongside in a packed way: we also store gmtp sport in the
 * unused nchildren field? No - that's used by election. Keep a shadow
 * table for (gmtp sport, join_ns).
 */
struct relayd_peerx {
	uint8_t used;
	uint8_t flowname[RELAYD_FLOWNAME_LEN];
	struct gmtp_hal_addr addr;
	uint16_t udp_port;
	uint16_t gmtp_port;
	uint64_t join_ns;
	int is_relay;
};

/* The shadow table is allocated after fx in relayd_new. */
static struct relayd_peerx *peer_tab(struct relayd *r)
{
	return (struct relayd_peerx *)(r->fx + r->cfg.max_flows);
}

static struct relayd_peerx *peerx_lookup(struct relayd *r,
					 const uint8_t *flowname,
					 const struct gmtp_hal_addr *addr,
					 uint16_t udp_port)
{
	struct relayd_peerx *tab = peer_tab(r);
	uint32_t i;

	for (i = 0; i < r->cfg.max_clients; i++)
		if (tab[i].used && tab[i].udp_port == udp_port &&
		    memcmp(tab[i].flowname, flowname, RELAYD_FLOWNAME_LEN) == 0 &&
		    gmtp_addr_eq(&tab[i].addr, addr))
			return &tab[i];
	return 0;
}

static struct relayd_peerx *peerx_add(struct relayd *r, const uint8_t *flowname,
				      const struct gmtp_hal_addr *addr,
				      uint16_t udp_port, uint16_t gmtp_port)
{
	struct relayd_peerx *tab = peer_tab(r);
	struct relayd_peerx *p;
	uint32_t i;

	p = peerx_lookup(r, flowname, addr, udp_port);
	if (p) {
		p->gmtp_port = gmtp_port;
		return p;
	}
	for (i = 0; i < r->cfg.max_clients; i++) {
		if (!tab[i].used) {
			memset(&tab[i], 0, sizeof(tab[i]));
			tab[i].used = 1;
			memcpy(tab[i].flowname, flowname, RELAYD_FLOWNAME_LEN);
			tab[i].addr = *addr;
			tab[i].udp_port = udp_port;
			tab[i].gmtp_port = gmtp_port;
			tab[i].join_ns = gmtp_hal_now_ns();
			return &tab[i];
		}
	}
	return 0;
}

static void peerx_remove(struct relayd *r, const uint8_t *flowname,
			 const struct gmtp_hal_addr *addr, uint16_t udp_port)
{
	struct relayd_peerx *p = peerx_lookup(r, flowname, addr, udp_port);

	if (p)
		p->used = 0;
}

static void peerx_remove_flow(struct relayd *r, const uint8_t *flowname)
{
	struct relayd_peerx *tab = peer_tab(r);
	uint32_t i;

	for (i = 0; i < r->cfg.max_clients; i++)
		if (tab[i].used &&
		    memcmp(tab[i].flowname, flowname, RELAYD_FLOWNAME_LEN) == 0)
			tab[i].used = 0;
}

static int same_trunk(const struct relayd_flowx *fx,
		      const struct gmtp_hal_addr *addr, uint16_t udp_port)
{
	return fx->has_trunk && gmtp_addr_eq(&fx->trunk_addr, addr) &&
	       fx->trunk_udp == udp_port;
}

static int send_reqnotify_peer(struct relayd *r, const struct relayd_peerx *p,
			       uint32_t seq)
{
	struct gmtp_wire_pkt pkt;

	fill_hdr(&pkt, GMTP_WIRE_REQUESTNOTIFY, r->relay_gmtp_port,
		 p->gmtp_port, seq, p->flowname);
	pkt.v.reqnotify.rn_code = 0;
	memcpy(pkt.v.reqnotify.relay_id, r->cfg.relay_id, RELAYD_RELAY_ID_LEN);
	pkt.v.reqnotify.max_nclients = GMTP_RELAY_DEFAULT_MAX_NCLIENTS;
	if (r->has_mcast && !r->cfg.unicast_fanout) {
		(void)gmtp_addr_to_ipv4_field(&r->mcast,
					      pkt.v.reqnotify.mcst_addr);
		pkt.v.reqnotify.mcst_port = r->cfg.mcast_port;
	}
	return send_inner(r, &p->addr, p->udp_port, &pkt, 0, 0, 0, 0, 0);
}

static int send_register_reply(struct relayd *r, const struct relayd_peerx *p,
			       uint32_t seq)
{
	struct gmtp_wire_pkt pkt;

	fill_hdr(&pkt, GMTP_WIRE_REGISTER_REPLY, r->relay_gmtp_port,
		 p->gmtp_port, seq, p->flowname);
	pkt.v.route.nrelays = 1;
	pkt.hdr.hdrlen = (uint16_t)gmtp_wire_needed_hdrlen(&pkt);
	memcpy(pkt.relays[0].id, r->cfg.relay_id, RELAYD_RELAY_ID_LEN);
	(void)gmtp_addr_to_ipv4_field(&r->local, pkt.relays[0].ip);
	return send_inner(r, &p->addr, p->udp_port, &pkt, 0, 0, 0, 0, 0);
}

static int send_route_notify(struct relayd *r, const struct relayd_peerx *p,
			     uint32_t seq)
{
	struct gmtp_wire_pkt pkt;

	fill_hdr(&pkt, GMTP_WIRE_ROUTE_NOTIFY, r->relay_gmtp_port,
		 p->gmtp_port, seq, p->flowname);
	pkt.v.route.nrelays = 1;
	pkt.hdr.hdrlen = (uint16_t)gmtp_wire_needed_hdrlen(&pkt);
	memcpy(pkt.relays[0].id, r->cfg.relay_id, RELAYD_RELAY_ID_LEN);
	(void)gmtp_addr_to_ipv4_field(&r->local, pkt.relays[0].ip);
	return send_inner(r, &p->addr, p->udp_port, &pkt, 0, 0, 0, 0, 0);
}

static int send_close_to(struct relayd *r, const struct gmtp_hal_addr *addr,
			 uint16_t udp_port, uint16_t gmtp_port,
			 const uint8_t *flowname, uint32_t seq)
{
	struct gmtp_wire_pkt p;

	fill_hdr(&p, GMTP_WIRE_CLOSE, r->relay_gmtp_port, gmtp_port, seq,
		 flowname);
	if (udp_port == 0 && r->gw.ready)
		return GMTP_OK; /* native CLOSE is built by the caller */
	return send_inner(r, addr, udp_port, &p, 0, 0, 0, 0, 0);
}

static void close_flow(struct relayd *r, const uint8_t *flowname, uint32_t seq,
		       const struct gmtp_hal_addr *except, uint16_t except_udp)
{
	struct relayd_peerx *tab = peer_tab(r);
	struct relayd_flowx *fx = flowx_find(r, flowname);
	uint32_t i;

	for (i = 0; i < r->cfg.max_clients; i++) {
		if (!tab[i].used ||
		    memcmp(tab[i].flowname, flowname, RELAYD_FLOWNAME_LEN) != 0)
			continue;
		if (except && gmtp_addr_eq(&tab[i].addr, except) &&
		    tab[i].udp_port == except_udp)
			continue;
		(void)send_close_to(r, &tab[i].addr, tab[i].udp_port,
				    tab[i].gmtp_port, flowname, seq);
	}
	if (fx && fx->has_trunk && fx->trunk_native && r->gw.ready) {
		uint8_t inner[128];
		struct gmtp_wire_pkt p;
		size_t n;

		fill_hdr(&p, GMTP_WIRE_CLOSE, r->relay_gmtp_port,
			 fx->trunk_gmtp, seq, flowname);
		n = gmtp_wire_build(&p, inner, sizeof(inner));
		if (n)
			(void)relayd_gateway_send(&r->gw, &fx->trunk_addr,
						  fx->trunk_proto, inner, n);
	}
	peerx_remove_flow(r, flowname);
	if (fx)
		fx->used = 0;
	(void)gmtp_relay_flow_remove(&r->store, flowname);
	refresh_gauges(r);
}

static int fanout_data(struct relayd *r, struct relayd_flowx *fx,
		       const struct gmtp_wire_pkt *in, const uint8_t *payload,
		       size_t plen, const struct gmtp_hal_addr *from,
		       uint16_t from_udp)
{
	struct relayd_peerx *tab = peer_tab(r);
	uint32_t i;
	uint32_t nout = 0;
	int native = fx->trunk_native;

	for (i = 0; i < r->cfg.max_clients; i++) {
		struct gmtp_wire_pkt p;
		int rc;

		if (!tab[i].used ||
		    memcmp(tab[i].flowname, fx->flowname,
			   RELAYD_FLOWNAME_LEN) != 0)
			continue;
		if (gmtp_addr_eq(&tab[i].addr, from) &&
		    tab[i].udp_port == from_udp)
			continue;
		p = *in;
		p.hdr.sport = r->relay_gmtp_port;
		p.hdr.dport = tab[i].gmtp_port;
		p.hdr.hdrlen = (uint16_t)gmtp_wire_min_hdrlen(p.hdr.type);
		rc = send_inner(r, &tab[i].addr, tab[i].udp_port, &p, payload,
				plen, native, fx->trunk_proto,
				native ? &fx->trunk_addr : 0);
		if (rc == GMTP_OK) {
			nout++;
			if (!fx->join_recorded && tab[i].join_ns) {
				uint64_t ms = (gmtp_hal_now_ns() -
					       tab[i].join_ns) / 1000000ull;

				r->m.join_latency_ms_last = ms;
				r->m.join_latency_ms_sum += ms;
				r->m.join_latency_ms_count++;
				fx->join_recorded = 1;
			}
		}
	}
	if (r->cfg.unicast_fanout == 0 && r->has_mcast) {
		struct gmtp_wire_pkt p = *in;

		p.hdr.sport = r->relay_gmtp_port;
		p.hdr.dport = r->cfg.mcast_port;
		if (send_inner(r, &r->mcast, r->cfg.mcast_port, &p, payload,
			       plen, 0, 0, 0) == GMTP_OK)
			nout++;
	}
	if (r->cfg.unicast_fanout == 0 && r->has_mcast6) {
		struct gmtp_wire_pkt p = *in;

		p.hdr.sport = r->relay_gmtp_port;
		p.hdr.dport = r->cfg.mcast6_port;
		if (send_inner(r, &r->mcast6, r->cfg.mcast6_port, &p, payload,
			       plen, 0, 0, 0) == GMTP_OK)
			nout++;
	}
	r->m.fanout_copies_out += nout;
	if (nout > 0)
		r->m.bandwidth_saved_bytes_total +=
			(uint64_t)(in->hdr.hdrlen + plen) * (uint64_t)nout;
	return GMTP_OK;
}

static int handle_request(struct relayd *r, const struct gmtp_udp_pkt *pkt,
			  const struct gmtp_hal_addr *from, uint16_t udp_port)
{
	const uint8_t *fn = pkt->inner.hdr.flowname;
	struct relayd_flowx *fx;
	struct relayd_peerx *px;
	struct gmtp_udp_addrs addrs;
	int rc;

	rc = ensure_flow(r, fn);
	if (rc != GMTP_OK)
		return rc;
	fx = flowx_find(r, fn);
	if (!gmtp_relay_client_add(&r->store, fn, from, udp_port))
		return GMTP_ENOBUFS;
	px = peerx_add(r, fn, from, udp_port, pkt->inner.hdr.sport);
	if (!px)
		return GMTP_ENOBUFS;
	if (fx->first_req_ns == 0)
		fx->first_req_ns = px->join_ns;
	(void)send_reqnotify_peer(r, px, pkt->inner.hdr.seq);
	memset(&addrs, 0, sizeof(addrs));
	(void)gmtp_udp_collect_addrs(pkt, 0, 0, &addrs);
	if (addrs.has_target)
		(void)maybe_register_upstream(r, fx, &addrs.target,
					      addrs.target_udp_port,
					      pkt->inner.hdr.dport,
					      pkt->inner.hdr.seq);
	else
		(void)maybe_register_upstream(r, fx, 0, 0,
					      pkt->inner.hdr.dport,
					      pkt->inner.hdr.seq);
	refresh_gauges(r);
	return GMTP_OK;
}

static int handle_register(struct relayd *r, const struct gmtp_udp_pkt *pkt,
			   const struct gmtp_hal_addr *from, uint16_t udp_port)
{
	const uint8_t *fn = pkt->inner.hdr.flowname;
	struct relayd_flowx *fx;
	struct relayd_peerx *px;
	int rc;

	rc = ensure_flow(r, fn);
	if (rc != GMTP_OK)
		return rc;
	fx = flowx_find(r, fn);
	if (!gmtp_relay_client_add(&r->store, fn, from, udp_port))
		return GMTP_ENOBUFS;
	px = peerx_add(r, fn, from, udp_port, pkt->inner.hdr.sport);
	if (!px)
		return GMTP_ENOBUFS;
	px->is_relay = 1;
	(void)send_register_reply(r, px, pkt->inner.hdr.seq);
	(void)send_route_notify(r, px, pkt->inner.hdr.seq);
	(void)maybe_register_upstream(r, fx, 0, 0, pkt->inner.hdr.dport,
				      pkt->inner.hdr.seq);
	refresh_gauges(r);
	return GMTP_OK;
}

static int handle_register_reply(struct relayd *r,
				 const struct gmtp_udp_pkt *pkt)
{
	struct relayd_peerx *tab = peer_tab(r);
	const uint8_t *fn = pkt->inner.hdr.flowname;
	uint32_t i;

	for (i = 0; i < r->cfg.max_clients; i++)
		if (tab[i].used &&
		    memcmp(tab[i].flowname, fn, RELAYD_FLOWNAME_LEN) == 0)
			(void)send_route_notify(r, &tab[i], pkt->inner.hdr.seq);
	return GMTP_OK;
}

static int handle_route_notify(struct relayd *r, const struct gmtp_udp_pkt *pkt,
			       const struct gmtp_hal_addr *from,
			       uint16_t udp_port)
{
	struct relayd_peerx *tab = peer_tab(r);
	const uint8_t *fn = pkt->inner.hdr.flowname;
	uint32_t i;
	struct gmtp_wire_pkt out = pkt->inner;

	if (out.v.route.nrelays < GMTP_WIRE_MAX_RELAYS) {
		uint8_t i4[4];

		memcpy(out.relays[out.v.route.nrelays].id, r->cfg.relay_id,
		       RELAYD_RELAY_ID_LEN);
		memset(i4, 0, sizeof(i4));
		(void)gmtp_addr_to_ipv4_field(&r->local, i4);
		memcpy(out.relays[out.v.route.nrelays].ip, i4, 4);
		out.v.route.nrelays++;
		out.hdr.hdrlen = (uint16_t)gmtp_wire_needed_hdrlen(&out);
	}
	for (i = 0; i < r->cfg.max_clients; i++) {
		if (!tab[i].used ||
		    memcmp(tab[i].flowname, fn, RELAYD_FLOWNAME_LEN) != 0)
			continue;
		if (gmtp_addr_eq(&tab[i].addr, from) &&
		    tab[i].udp_port == udp_port)
			continue;
		out.hdr.sport = r->relay_gmtp_port;
		out.hdr.dport = tab[i].gmtp_port;
		(void)send_inner(r, &tab[i].addr, tab[i].udp_port, &out, 0, 0,
				 0, 0, 0);
	}
	return GMTP_OK;
}

static int handle_elect(struct relayd *r, const struct gmtp_udp_pkt *pkt,
			const struct gmtp_hal_addr *from, uint16_t udp_port)
{
	enum gmtp_elect_code code;
	struct gmtp_wire_pkt out;
	const uint8_t *fn = pkt->inner.hdr.flowname;

	(void)ensure_flow(r, fn);
	(void)gmtp_relay_client_add(&r->store, fn, from, udp_port);
	(void)peerx_add(r, fn, from, udp_port, pkt->inner.hdr.sport);
	code = gmtp_relay_elect_request(&r->store, fn, from, udp_port,
					pkt->inner.v.elect_req.max_nclients);
	fill_hdr(&out, GMTP_WIRE_ELECT_RESPONSE, r->relay_gmtp_port,
		 pkt->inner.hdr.sport, pkt->inner.hdr.seq, fn);
	out.v.elect_resp.code = (uint8_t)code;
	return send_inner(r, from, udp_port, &out, 0, 0, 0, 0, 0);
}

static void note_seq(struct relayd *r, struct relayd_flowx *fx, uint32_t seq)
{
	if (fx->has_seq && seq > fx->last_seq + 1) {
		uint64_t gap = (uint64_t)seq - (uint64_t)fx->last_seq - 1ull;

		r->m.packet_loss_total += gap;
	}
	fx->last_seq = seq;
	fx->has_seq = 1;
}

static int handle_data(struct relayd *r, const struct gmtp_udp_pkt *pkt,
		       const uint8_t *raw, size_t raw_len,
		       const struct gmtp_hal_addr *from, uint16_t udp_port,
		       int native, uint8_t proto)
{
	const uint8_t *fn = pkt->inner.hdr.flowname;
	struct relayd_flowx *fx;
	const uint8_t *payload;
	size_t plen, off;
	int rc;

	rc = ensure_flow(r, fn);
	if (rc != GMTP_OK)
		return rc;
	fx = flowx_find(r, fn);
	if (!fx->has_trunk) {
		fx->has_trunk = 1;
		fx->trunk_native = native;
		fx->trunk_proto = proto ? proto : GMTP_IPPROTO_IANA;
		fx->trunk_addr = *from;
		fx->trunk_udp = udp_port;
		fx->trunk_gmtp = pkt->inner.hdr.sport;
	} else if (!same_trunk(fx, from, udp_port)) {
		/* Data from a receiver is ignored (media is server->client). */
		return GMTP_OK;
	}
	off = pkt->inner.payload_off;
	if (off == 0)
		off = gmtp_wire_min_hdrlen(pkt->inner.hdr.type);
	if (pkt->shim.inner_off + off > raw_len)
		return GMTP_EPROTO;
	plen = pkt->inner.payload_len;
	if (plen == 0 && pkt->shim.inner_len > off)
		plen = pkt->shim.inner_len - off;
	payload = raw + pkt->shim.inner_off + off;
	r->m.trunk_copies_in++;
	note_seq(r, fx, pkt->inner.hdr.seq);
	(void)fanout_data(r, fx, &pkt->inner, payload, plen, from, udp_port);
	refresh_gauges(r);
	return GMTP_OK;
}

static int handle_close(struct relayd *r, const struct gmtp_udp_pkt *pkt,
			const struct gmtp_hal_addr *from, uint16_t udp_port)
{
	const uint8_t *fn = pkt->inner.hdr.flowname;
	struct relayd_flowx *fx = flowx_find(r, fn);

	if (fx && same_trunk(fx, from, udp_port)) {
		close_flow(r, fn, pkt->inner.hdr.seq, from, udp_port);
		return GMTP_OK;
	}
	(void)gmtp_relay_client_remove(&r->store, fn, from, udp_port);
	peerx_remove(r, fn, from, udp_port);
	refresh_gauges(r);
	if (fx && r->m.active_receivers == 0 && fx->has_trunk)
		close_flow(r, fn, pkt->inner.hdr.seq, from, udp_port);
	return GMTP_OK;
}

static int process_udp(struct relayd *r, const uint8_t *buf, size_t len,
		       const struct gmtp_hal_addr *from, uint16_t udp_port,
		       int native, uint8_t proto)
{
	struct gmtp_udp_pkt pkt;
	enum gmtp_udp_rule rule;
	uint8_t type;

	rule = gmtp_udp_receive(buf, len, 0, &pkt);
	if (rule != GMTP_UDP_OK || !pkt.has_inner)
		return GMTP_EPROTO;
	if (!peer_allowed(r, from, udp_port) ||
	    !flow_allowed(r, pkt.inner.hdr.flowname)) {
		rlog(r, RELAYD_LOG_WARN, "packet dropped by allow-list");
		return GMTP_ECONNREFUSED;
	}
	type = pkt.inner.hdr.type;
	if (type == GMTP_WIRE_REQUEST)
		return handle_request(r, &pkt, from, udp_port);
	if (type == GMTP_WIRE_REGISTER)
		return handle_register(r, &pkt, from, udp_port);
	if (type == GMTP_WIRE_REGISTER_REPLY)
		return handle_register_reply(r, &pkt);
	if (type == GMTP_WIRE_ROUTE_NOTIFY)
		return handle_route_notify(r, &pkt, from, udp_port);
	if (type == GMTP_WIRE_ELECT_REQUEST)
		return handle_elect(r, &pkt, from, udp_port);
	if (type == GMTP_WIRE_DATA || type == GMTP_WIRE_DATAACK)
		return handle_data(r, &pkt, buf, len, from, udp_port, native,
				   proto);
	if (type == GMTP_WIRE_CLOSE || type == GMTP_WIRE_RESET)
		return handle_close(r, &pkt, from, udp_port);
	return GMTP_OK;
}

int relayd_inject_native(struct relayd *r, uint8_t family, const uint8_t *addr,
			 uint8_t ipproto, const uint8_t *inner, size_t inner_len)
{
	uint8_t udp[RELAYD_PKT_MAX];
	size_t ulen = 0;
	struct gmtp_hal_addr src;
	int rc;

	if (!r || !addr || !inner)
		return GMTP_EINVAL;
	gmtp_addr_clear(&src);
	if (family == GMTP_HAL_AF_INET6)
		gmtp_addr_set_ipv6(&src, addr, 0);
	else
		gmtp_addr_set_ipv4(&src, addr);
	rc = relayd_gateway_native_to_udp(inner, inner_len, family, addr,
					  ipproto, udp, sizeof(udp), &ulen);
	if (rc != GMTP_OK)
		return rc;
	dlock(r);
	rc = process_udp(r, udp, ulen, &src, 0, 1, ipproto);
	dunlock(r);
	return rc;
}

static void handle_http_req(struct relayd *r, int slot, const char *req)
{
	char body[4096];
	char resp[4600];
	int json = 0, n, rc;
	const char *type = "application/openmetrics-text; version=1.0.0; charset=utf-8";
	int code = 200;

	if (strstr(req, "GET /metrics.json") == req ||
	    strstr(req, "GET /json") == req)
		json = 1;
	else if (strstr(req, "GET /metrics") != req &&
		 strstr(req, "GET / ") != req) {
		code = 404;
		json = 0;
	}
	if (json)
		type = "application/json; charset=utf-8";
	if (code == 200) {
		refresh_gauges(r);
		n = relayd_metrics_render(r, body, sizeof(body), json);
		if (n < 0) {
			code = 500;
			n = 0;
			body[0] = 0;
		}
	} else {
		n = snprintf(body, sizeof(body), "not found\n");
	}
	rc = snprintf(resp, sizeof(resp),
		      "HTTP/1.0 %d %s\r\n"
		      "Content-Type: %s\r\n"
		      "Content-Length: %d\r\n"
		      "Connection: close\r\n"
		      "\r\n%s",
		      code, code == 200 ? "OK" : (code == 404 ? "Not Found" : "Error"),
		      type, n < 0 ? 0 : n, body);
	if (rc > 0)
		(void)relayd_tcp_sendall(r->http_c[slot], resp, (size_t)rc);
	relayd_sock_close(r->http_c[slot]);
	r->http_c[slot] = 0;
	r->http_used[slot] = 0;
}

static void on_http_listen(struct relayd *r)
{
	relayd_sock *c = 0;
	int i, rc;

	rc = relayd_tcp_accept(r->http_ls, &c, 0, 0);
	if (rc != GMTP_OK || !c)
		return;
	for (i = 0; i < RELAYD_HTTP_MAX; i++) {
		if (!r->http_c[i]) {
			r->http_c[i] = c;
			r->http_used[i] = 0;
			r->http_buf[i][0] = 0;
			return;
		}
	}
	relayd_sock_close(c);
}

static void on_http_client(struct relayd *r, int slot)
{
	size_t got = 0;
	int rc;

	rc = relayd_tcp_recv(r->http_c[slot],
			     r->http_buf[slot] + r->http_used[slot],
			     sizeof(r->http_buf[slot]) - r->http_used[slot] - 1,
			     &got);
	if (rc == GMTP_EAGAIN)
		return;
	if (rc != GMTP_OK || got == 0) {
		relayd_sock_close(r->http_c[slot]);
		r->http_c[slot] = 0;
		r->http_used[slot] = 0;
		return;
	}
	r->http_used[slot] += got;
	r->http_buf[slot][r->http_used[slot]] = 0;
	if (strstr(r->http_buf[slot], "\r\n\r\n") != 0)
		handle_http_req(r, slot, r->http_buf[slot]);
}

static void on_udp(struct relayd *r)
{
	uint8_t buf[RELAYD_PKT_MAX];
	size_t n = 0;
	struct gmtp_hal_addr from;
	uint16_t port = 0;
	int rc;

	rc = relayd_udp_recvfrom(r->udp, buf, sizeof(buf), &n, &from, &port);
	if (rc != GMTP_OK)
		return;
	dlock(r);
	(void)process_udp(r, buf, n, &from, port, 0, 0);
	dunlock(r);
}

static void on_gateway(struct relayd *r)
{
	uint8_t inner[RELAYD_PKT_MAX];
	size_t n = 0;
	struct gmtp_hal_addr src;
	uint8_t proto = 0;
	int rc;

	rc = relayd_gateway_recv(&r->gw, inner, sizeof(inner), &n, &src, &proto);
	if (rc != GMTP_OK)
		return;
	(void)relayd_inject_native(r, src.family, src.bytes, proto, inner, n);
}

static void shutdown_flows(struct relayd *r)
{
	uint32_t i;

	dlock(r);
	for (i = 0; i < r->cfg.max_flows; i++) {
		if (r->fx[i].used)
			close_flow(r, r->fx[i].flowname, r->fx[i].last_seq + 1,
				   0, 0);
	}
	dunlock(r);
}

struct relayd *relayd_new(const struct relayd_config *c)
{
	struct relayd *r;
	size_t extra;

	if (!c)
		return 0;
	r = (struct relayd *)calloc(1, sizeof(*r));
	if (!r)
		return 0;
	r->cfg = *c;
	if (r->cfg.max_flows == 0)
		r->cfg.max_flows = 256;
	if (r->cfg.max_clients == 0)
		r->cfg.max_clients = 1024;
	r->relay_gmtp_port = RELAYD_GMTP_PORT;
	relayd_flag_init(&r->stop);
	extra = (size_t)r->cfg.max_flows * sizeof(*r->fx) +
		(size_t)r->cfg.max_clients * sizeof(struct relayd_peerx);
	r->fx = (struct relayd_flowx *)calloc(1, extra);
	if (!r->fx) {
		free(r);
		return 0;
	}
	if (gmtp_relay_store_init(&r->store, r->cfg.max_flows,
				  r->cfg.max_clients) != GMTP_OK) {
		free(r->fx);
		free(r);
		return 0;
	}
	if (!r->cfg.has_relay_id)
		gmtp_hal_random_bytes(r->cfg.relay_id, RELAYD_RELAY_ID_LEN);
	r->m.continuity_ratio = 1.0;
	if (relayd_mutex_init(&r->mu) != GMTP_OK) {
		gmtp_relay_store_destroy(&r->store);
		free(r->fx);
		free(r);
		return 0;
	}
	return r;
}

int relayd_start(struct relayd *r)
{
	struct gmtp_hal_addr bind_addr, maddr;
	uint16_t p = 0;
	int rc;
	uint8_t fam;

	if (!r)
		return GMTP_EINVAL;
	if (relayd_net_init() != GMTP_OK)
		return GMTP_EIO;
	rc = relayd_resolve(r->cfg.listen_host, r->cfg.listen_port, 0,
			    &bind_addr, &p);
	if (rc != GMTP_OK)
		return rc;
	fam = bind_addr.family ? bind_addr.family : GMTP_HAL_AF_INET4;
	rc = relayd_udp_open(&r->udp, fam);
	if (rc != GMTP_OK)
		return rc;
	rc = relayd_udp_bind(r->udp, &bind_addr, r->cfg.listen_port);
	if (rc != GMTP_OK)
		return rc;
	(void)relayd_sock_set_nonblock(r->udp, 1);
	rc = relayd_udp_local(r->udp, &r->local, &r->local_port);
	if (rc != GMTP_OK)
		return rc;
	if (r->cfg.mcast_group[0]) {
		uint16_t mp = r->cfg.mcast_port;

		if (relayd_resolve(r->cfg.mcast_group, mp, GMTP_HAL_AF_INET4,
				   &maddr, &mp) == GMTP_OK) {
			r->mcast = maddr;
			r->has_mcast = 1;
		}
	}
	if (r->cfg.mcast6_group[0]) {
		uint16_t mp = r->cfg.mcast6_port;

		if (relayd_resolve(r->cfg.mcast6_group, mp, GMTP_HAL_AF_INET6,
				   &maddr, &mp) == GMTP_OK) {
			r->mcast6 = maddr;
			r->has_mcast6 = 1;
		}
	}
	if (r->cfg.upstream_host[0] && r->cfg.upstream_port) {
		uint16_t up = r->cfg.upstream_port;

		if (relayd_resolve(r->cfg.upstream_host, up, 0, &r->upstream,
				   &up) == GMTP_OK) {
			r->upstream_port = up;
			r->has_upstream = 1;
		}
	}
	if (r->cfg.metrics_host[0] || r->cfg.metrics_port || 1) {
		struct gmtp_hal_addr ha;
		uint16_t hp = r->cfg.metrics_port;
		const char *mh = r->cfg.metrics_host[0] ? r->cfg.metrics_host
							: "127.0.0.1";

		rc = relayd_resolve(mh, hp, 0, &ha, &hp);
		if (rc == GMTP_OK)
			rc = relayd_tcp_listen(&r->http_ls, &ha, hp);
		if (rc != GMTP_OK) {
			rlog(r, RELAYD_LOG_WARN, "metrics socket not bound");
			r->http_ls = 0;
			rc = GMTP_OK;
		} else {
			(void)relayd_sock_local(r->http_ls, &ha,
						&r->metrics_port);
		}
	}
	if (r->cfg.gateway_iana || r->cfg.gateway_experimental) {
		rc = relayd_gateway_open(&r->gw, r->cfg.gateway_iana,
					 r->cfg.gateway_experimental);
		if (rc != GMTP_OK)
			rlog(r, RELAYD_LOG_WARN,
			     "gateway raw sockets unavailable; UDP-only");
		rc = GMTP_OK;
	}
	r->started = 1;
	rlog(r, RELAYD_LOG_INFO, "listening");
	return GMTP_OK;
}

uint16_t relayd_listen_port(const struct relayd *r)
{
	return r ? r->local_port : 0;
}

uint16_t relayd_metrics_port(const struct relayd *r)
{
	return r ? r->metrics_port : 0;
}

int relayd_step(struct relayd *r, int timeout_ms)
{
	intptr_t h[8];
	int ready[8];
	unsigned n = 0, i;
	int map_http[RELAYD_HTTP_MAX];
	int idx_udp = -1, idx_ls = -1, idx_gw_base = -1;
	int rc;

	if (!r || !r->started)
		return GMTP_EINVAL;
	memset(map_http, -1, sizeof(map_http));
	if (r->udp) {
		idx_udp = (int)n;
		h[n++] = relayd_sock_handle(r->udp);
	}
	if (r->http_ls) {
		idx_ls = (int)n;
		h[n++] = relayd_sock_handle(r->http_ls);
	}
	for (i = 0; i < RELAYD_HTTP_MAX; i++) {
		if (r->http_c[i] && n < 8) {
			map_http[i] = (int)n;
			h[n++] = relayd_sock_handle(r->http_c[i]);
		}
	}
	if (r->gw.ready && r->gw.nhandles) {
		idx_gw_base = (int)n;
		for (i = 0; i < r->gw.nhandles && n < 8; i++)
			h[n++] = r->gw.handles[i];
	}
	for (i = 0; i < n; i++)
		ready[i] = 0;
	rc = relayd_poll_handles(h, n, ready, timeout_ms);
	if (rc == GMTP_EAGAIN)
		return GMTP_OK;
	if (rc != GMTP_OK)
		return rc;
	if (idx_udp >= 0 && ready[idx_udp])
		on_udp(r);
	if (idx_ls >= 0 && ready[idx_ls])
		on_http_listen(r);
	for (i = 0; i < RELAYD_HTTP_MAX; i++)
		if (map_http[i] >= 0 && ready[map_http[i]])
			on_http_client(r, (int)i);
	if (idx_gw_base >= 0) {
		for (i = 0; i < r->gw.nhandles; i++)
			if (ready[idx_gw_base + (int)i]) {
				on_gateway(r);
				break;
			}
	}
	return GMTP_OK;
}

int relayd_run(struct relayd *r)
{
	int rc = GMTP_OK;

	if (!r)
		return GMTP_EINVAL;
	if (!r->started) {
		rc = relayd_start(r);
		if (rc != GMTP_OK)
			return rc;
	}
	while (!relayd_flag_get(&r->stop)) {
		rc = relayd_step(r, 100);
		if (rc != GMTP_OK && rc != GMTP_EAGAIN)
			break;
	}
	shutdown_flows(r);
	return rc == GMTP_EAGAIN ? GMTP_OK : rc;
}

void relayd_request_stop(struct relayd *r)
{
	if (r)
		relayd_flag_set(&r->stop, 1);
}

void relayd_free(struct relayd *r)
{
	int i;

	if (!r)
		return;
	if (r->started)
		shutdown_flows(r);
	for (i = 0; i < RELAYD_HTTP_MAX; i++)
		if (r->http_c[i])
			relayd_sock_close(r->http_c[i]);
	if (r->http_ls)
		relayd_sock_close(r->http_ls);
	if (r->udp)
		relayd_sock_close(r->udp);
	relayd_gateway_close(&r->gw);
	gmtp_relay_store_destroy(&r->store);
	if (r->mu) {
		relayd_mutex_destroy(r->mu);
		r->mu = 0;
	}
	free(r->fx);
	free(r);
	relayd_net_shutdown();
}

int relayd_metrics_snapshot(struct relayd *r, struct relayd_metrics *out)
{
	if (!r || !out)
		return GMTP_EINVAL;
	dlock(r);
	refresh_gauges(r);
	*out = r->m;
	dunlock(r);
	return GMTP_OK;
}

int relayd_metrics_render(struct relayd *r, char *buf, size_t cap, int json)
{
	struct relayd_metrics m;
	int rc;

	rc = relayd_metrics_snapshot(r, &m);
	if (rc != GMTP_OK)
		return rc;
	return relayd_format_metrics(&m, buf, cap, json);
}
