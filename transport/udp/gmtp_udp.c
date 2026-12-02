/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gmtp_udp.c - GMTP-over-UDP shim and receive procedure (spec sections 4
 * and 5.4). Rule ids match the golden vectors in
 * tests/vectors/gmtp-over-udp/.
 */
#include "gmtp_udp.h"
#include "gmtp/proto.h"

static uint16_t ld16be(const uint8_t *b)
{
	return (uint16_t)(((uint16_t)b[0] << 8) | b[1]);
}

static void st16be(uint8_t *b, uint16_t v)
{
	b[0] = (uint8_t)(v >> 8);
	b[1] = (uint8_t)v;
}

static int opt_known(uint8_t typ)
{
	switch (typ) {
	case GMTP_UDP_OPT_PAD1:
	case GMTP_UDP_OPT_PADN:
	case GMTP_UDP_OPT_KEEPALIVE:
	case GMTP_UDP_OPT_PATH_TOKEN:
	case GMTP_UDP_OPT_TARGET:
	case GMTP_UDP_OPT_ADDR6:
	case GMTP_UDP_OPT_COOKIE:
	case GMTP_UDP_OPT_CHANNEL:
	case GMTP_UDP_OPT_UNICAST:
	case GMTP_UDP_OPT_ORIGIN:
		return 1;
	default:
		return 0;
	}
}

static int opt_repeatable(uint8_t typ)
{
	return typ == GMTP_UDP_OPT_PAD1 || typ == GMTP_UDP_OPT_PADN ||
	       typ == GMTP_UDP_OPT_ADDR6;
}

static const char *const gmtp_udp_rule_names[] = {
	"ok",
	"S1", "S2", "S3", "S4", "S5", "S6", "S7", "S8", "S9", "S10",
	"O1", "O2", "O3", "O4", "O5", "O6", "O7",
	"P1", "P2", "P3", "P4", "P5", "P6", "P7",
	"A1", "R1", "B1"
};

const char *gmtp_udp_rule_name(enum gmtp_udp_rule rule)
{
	unsigned int i = (unsigned int)rule;

	if (i >= sizeof(gmtp_udp_rule_names) / sizeof(gmtp_udp_rule_names[0]))
		return "unknown";
	return gmtp_udp_rule_names[i];
}

uint16_t gmtp_udp_shim_checksum(const uint8_t *payload, size_t len)
{
	uint32_t sum;
	size_t i;

	/* Checksum field (octets 6..7) is treated as zero. 0..5 is even. */
	sum = 0;
	for (i = 0; i + 1 < 6 && i + 1 < len; i += 2)
		sum += (uint32_t)(((uint16_t)payload[i] << 8) | payload[i + 1]);
	for (i = 8; i + 1 < len; i += 2)
		sum += (uint32_t)(((uint16_t)payload[i] << 8) | payload[i + 1]);
	if (len > 8 && (len & 1u) != 0)
		sum += (uint32_t)payload[len - 1] << 8;
	while (sum >> 16)
		sum = (sum & 0xffffu) + (sum >> 16);
	sum = (~sum) & 0xffffu;
	if (sum == 0)
		sum = 0xffffu;
	return (uint16_t)sum;
}

size_t gmtp_udp_build(uint8_t k, uint8_t profile,
		      const uint8_t *opts, size_t opts_len,
		      const uint8_t *inner, size_t inner_len,
		      uint8_t *out, size_t cap)
{
	size_t shim_len, total;
	uint16_t csum;

	if ((opts_len & 3u) != 0)
		return 0;
	if (k) {
		if (profile != 0 || inner_len != 0)
			return 0;
	} else if (profile == 0) {
		return 0;
	}
	shim_len = GMTP_UDP_SHIM_MIN + opts_len;
	if (shim_len > 1020u)
		return 0;
	total = shim_len + inner_len;
	if (total > cap || (shim_len / 4u) > 255u)
		return 0;
	gmtp_hal_memset(out, 0, total);
	out[0] = GMTP_UDP_MAGIC0;
	out[1] = GMTP_UDP_MAGIC1;
	out[2] = (uint8_t)((GMTP_UDP_SVER << 4) | ((k & 1u) << 3) | (1u << 2));
	out[3] = (uint8_t)(shim_len / 4u);
	out[4] = profile;
	out[5] = 0;
	out[6] = 0;
	out[7] = 0;
	if (opts_len)
		gmtp_hal_memcpy(out + 8, opts, opts_len);
	if (inner_len)
		gmtp_hal_memcpy(out + shim_len, inner, inner_len);
	csum = gmtp_udp_shim_checksum(out, total);
	st16be(out + 6, csum);
	return total;
}

static enum gmtp_udp_rule parse_options(const uint8_t *buf, size_t end,
					struct gmtp_udp_shim *s)
{
	size_t off = 8;
	unsigned int seen = 0; /* bit per known non-repeatable type (low 5 bits + ORIGIN) */

	s->nopts = 0;
	while (off < end) {
		uint8_t typ, length;
		struct gmtp_udp_opt *o;

		if (s->nopts >= GMTP_UDP_MAX_OPTIONS)
			return GMTP_UDP_O1;
		typ = buf[off];
		if (typ == GMTP_UDP_OPT_PAD1) {
			o = &s->opts[s->nopts++];
			o->type = typ;
			o->length = 1;
			o->val = buf + off;
			o->val_len = 0;
			off += 1;
			continue;
		}
		if (off + 1 >= end)
			return GMTP_UDP_O1;
		length = buf[off + 1];
		if (length < 2 || (size_t)off + length > end)
			return GMTP_UDP_O1;
		if (opt_known(typ) && !opt_repeatable(typ)) {
			unsigned int bit = typ == GMTP_UDP_OPT_ORIGIN ? 16u : typ;
			if (seen & (1u << bit))
				return GMTP_UDP_O3;
			seen |= (1u << bit);
		}
		if (!opt_known(typ) && (typ & 0x80u) == 0)
			return GMTP_UDP_O2;
		o = &s->opts[s->nopts++];
		o->type = typ;
		o->length = length;
		o->val = buf + off + 2;
		o->val_len = (uint8_t)(length - 2);
		off += length;
	}
	return GMTP_UDP_OK;
}

static enum gmtp_udp_rule check_opt_value(const struct gmtp_udp_opt *o)
{
	const uint8_t *v = o->val;
	uint8_t typ = o->type, fam, kind;

	switch (typ) {
	case GMTP_UDP_OPT_PAD1:
		return GMTP_UDP_OK;
	case GMTP_UDP_OPT_PADN:
		return GMTP_UDP_OK;
	case GMTP_UDP_OPT_KEEPALIVE:
		if (o->length != 10)
			return GMTP_UDP_O4;
		kind = v[0];
		if (kind > 2 || v[1] != 0)
			return GMTP_UDP_O4;
		if (kind == GMTP_UDP_KA_KEEPALIVE && ld16be(v + 6) != 0)
			return GMTP_UDP_O4;
		return GMTP_UDP_OK;
	case GMTP_UDP_OPT_PATH_TOKEN:
	case GMTP_UDP_OPT_COOKIE:
		return o->length == 10 ? GMTP_UDP_OK : GMTP_UDP_O4;
	case GMTP_UDP_OPT_TARGET:
		if (o->val_len < 2)
			return GMTP_UDP_O4;
		fam = v[0];
		if (!((fam == 4 && o->length == 10) || (fam == 6 && o->length == 22)))
			return GMTP_UDP_O4;
		if (v[1] != 0 || ld16be(v + 2) == 0)
			return GMTP_UDP_O4;
		return GMTP_UDP_OK;
	case GMTP_UDP_OPT_ADDR6:
		return o->length == 20 ? GMTP_UDP_OK : GMTP_UDP_O4;
	case GMTP_UDP_OPT_CHANNEL:
		if (o->length != 4)
			return GMTP_UDP_O4;
		if (ld16be(v) == 0)
			return GMTP_UDP_O4;
		return GMTP_UDP_OK;
	case GMTP_UDP_OPT_UNICAST:
		return o->length == 2 ? GMTP_UDP_OK : GMTP_UDP_O4;
	case GMTP_UDP_OPT_ORIGIN:
		if (o->val_len < 2)
			return GMTP_UDP_O4;
		fam = v[0];
		if (!((fam == 4 && o->length == 8) || (fam == 6 && o->length == 20)))
			return GMTP_UDP_O4;
		if (!(v[1] == GMTP_IPPROTO_IANA ||
		      v[1] == GMTP_IPPROTO_EXPERIMENTAL ||
		      v[1] == GMTP_IPPROTO_UDP))
			return GMTP_UDP_O4;
		return GMTP_UDP_OK;
	default:
		return GMTP_UDP_OK; /* unknown skip-bit options already accepted */
	}
}

static const struct gmtp_udp_opt *find_opt(const struct gmtp_udp_shim *s, uint8_t typ)
{
	unsigned int i;

	for (i = 0; i < s->nopts; i++)
		if (s->opts[i].type == typ)
			return &s->opts[i];
	return 0;
}

static int ipv4_is_zero(const uint8_t *a)
{
	return a[0] == 0 && a[1] == 0 && a[2] == 0 && a[3] == 0;
}

static int addr_eq(uint8_t family, const uint8_t *a, const uint8_t *b)
{
	return gmtp_hal_memcmp(a, b, family == 6 ? 16u : 4u) == 0;
}

static enum gmtp_udp_rule check_o5(const struct gmtp_udp_pkt *pkt, int k,
				   const struct gmtp_udp_rx_ctx *ctx)
{
	unsigned int i;
	unsigned int itype = pkt->has_inner ? pkt->inner.hdr.type : 0xffu;
	const struct gmtp_udp_opt *ch;

	for (i = 0; i < pkt->shim.nopts; i++) {
		uint8_t typ = pkt->shim.opts[i].type;

		if (!opt_known(typ))
			continue;
		if (typ == GMTP_UDP_OPT_PAD1 || typ == GMTP_UDP_OPT_PADN)
			continue;
		if (k) {
			if (typ != GMTP_UDP_OPT_KEEPALIVE &&
			    typ != GMTP_UDP_OPT_PATH_TOKEN &&
			    typ != GMTP_UDP_OPT_COOKIE &&
			    typ != GMTP_UDP_OPT_ORIGIN)
				return GMTP_UDP_O5;
			continue;
		}
		switch (typ) {
		case GMTP_UDP_OPT_KEEPALIVE:
			return GMTP_UDP_O5;
		case GMTP_UDP_OPT_TARGET:
			if (itype != GMTP_WIRE_REQUEST && itype != GMTP_WIRE_REGISTER)
				return GMTP_UDP_O5;
			break;
		case GMTP_UDP_OPT_UNICAST:
			if (itype != GMTP_WIRE_REQUEST)
				return GMTP_UDP_O5;
			break;
		case GMTP_UDP_OPT_CHANNEL:
			if (!(itype == GMTP_WIRE_ACK ||
			      itype == GMTP_WIRE_ELECT_REQUEST ||
			      itype == GMTP_WIRE_ELECT_RESPONSE ||
			      itype == GMTP_WIRE_CLOSE ||
			      itype == GMTP_WIRE_RESET))
				return GMTP_UDP_O5;
			break;
		default:
			break;
		}
	}

	ch = find_opt(&pkt->shim, GMTP_UDP_OPT_CHANNEL);
	if (ch && pkt->has_inner && ctx) {
		uint16_t handle = ld16be(ch->val);
		enum gmtp_udp_role role = ctx->role;

		if (role == GMTP_UDP_ROLE_RELAY) {
			if (handle != pkt->inner.hdr.dport)
				return GMTP_UDP_O5;
		} else if (role == GMTP_UDP_ROLE_CLIENT ||
			   role == GMTP_UDP_ROLE_REPORTER) {
			if (handle != pkt->inner.hdr.sport)
				return GMTP_UDP_O5;
		} else if (handle != pkt->inner.hdr.dport &&
			   handle != pkt->inner.hdr.sport) {
			return GMTP_UDP_O5;
		}
	} else if (ch && pkt->has_inner && !ctx) {
		uint16_t handle = ld16be(ch->val);

		if (handle != pkt->inner.hdr.dport &&
		    handle != pkt->inner.hdr.sport)
			return GMTP_UDP_O5;
	}
	return GMTP_UDP_OK;
}

static enum gmtp_udp_rule check_a1(const struct gmtp_udp_pkt *pkt,
				   const uint8_t *inner)
{
	unsigned int i, j;
	uint8_t seen_fid[8];
	uint8_t seen_idx[8];
	unsigned int nseen = 0;

	if (!pkt->has_inner)
		return GMTP_UDP_OK;
	gmtp_hal_memset(seen_fid, 0, sizeof(seen_fid));
	gmtp_hal_memset(seen_idx, 0, sizeof(seen_idx));
	for (i = 0; i < pkt->shim.nopts; i++) {
		const struct gmtp_udp_opt *o = &pkt->shim.opts[i];
		uint8_t fid, idx, typ;
		const uint8_t *field;

		if (o->type != GMTP_UDP_OPT_ADDR6)
			continue;
		if (o->val_len < 18)
			return GMTP_UDP_A1;
		fid = o->val[0];
		idx = o->val[1];
		typ = pkt->inner.hdr.type;
		if (fid == 0 || fid == 3 || fid > 5)
			return GMTP_UDP_A1;
		switch (fid) {
		case 1:
			if (!(typ == GMTP_WIRE_DELEGATE || typ == GMTP_WIRE_DELEGATE_REPLY) ||
			    idx != 0)
				return GMTP_UDP_A1;
			field = pkt->inner.v.delegate.relay.ip;
			break;
		case 2:
			if (typ != GMTP_WIRE_REQUESTNOTIFY || idx != 0)
				return GMTP_UDP_A1;
			field = pkt->inner.v.reqnotify.mcst_addr;
			break;
		case 4:
			if (!(typ == GMTP_WIRE_REGISTER_REPLY || typ == GMTP_WIRE_ROUTE_NOTIFY) ||
			    idx >= pkt->inner.v.route.nrelays)
				return GMTP_UDP_A1;
			field = pkt->inner.relays[idx].ip;
			break;
		case 5:
			if (typ != GMTP_WIRE_RELAYQUERY_REPLY || idx != 0)
				return GMTP_UDP_A1;
			if (!inner || pkt->inner.payload_len < GMTP_WIRE_RELAY_LEN)
				return GMTP_UDP_A1;
			field = inner + pkt->inner.payload_off + GMTP_WIRE_RELAY_ID_LEN;
			break;
		default:
			return GMTP_UDP_A1;
		}
		if (field && !ipv4_is_zero(field))
			return GMTP_UDP_A1;
		for (j = 0; j < nseen; j++)
			if (seen_fid[j] == fid && seen_idx[j] == idx)
				return GMTP_UDP_A1;
		if (nseen < 8) {
			seen_fid[nseen] = fid;
			seen_idx[nseen] = idx;
			nseen++;
		}
	}
	return GMTP_UDP_OK;
}

static int handle_match(const struct gmtp_udp_handle *h,
			const struct gmtp_udp_rx_ctx *ctx,
			const struct gmtp_wire_pkt *inner)
{
	if (!ctx->has_src)
		return 1;
	if (h->udp_port != 0 && ctx->src_udp_port != 0 &&
	    h->udp_port != ctx->src_udp_port)
		return 0;
	if (h->family != 0 && ctx->src_family != 0 &&
	    (h->family != ctx->src_family ||
	     !addr_eq(h->family, h->udp_addr, ctx->src_udp_addr)))
		return 0;
	if (inner->hdr.sport != h->gmtp_port)
		return 0;
	return 1;
}

static enum gmtp_udp_rule check_r1(const struct gmtp_udp_pkt *pkt,
				   const struct gmtp_udp_rx_ctx *ctx)
{
	const struct gmtp_udp_opt *ch;
	uint16_t handle;
	size_t i;

	if (!ctx || ctx->role != GMTP_UDP_ROLE_RELAY)
		return GMTP_UDP_OK;
	ch = find_opt(&pkt->shim, GMTP_UDP_OPT_CHANNEL);
	if (!ch)
		return GMTP_UDP_OK;
	handle = ld16be(ch->val);
	for (i = 0; i < ctx->nhandles; i++) {
		if (ctx->handles[i].handle == handle &&
		    handle_match(&ctx->handles[i], ctx, &pkt->inner))
			return GMTP_UDP_OK;
	}
	return GMTP_UDP_R1;
}

static int reporter_conn_match(const struct gmtp_udp_rx_ctx *ctx,
			       const struct gmtp_wire_pkt *inner)
{
	if (ctx->reporter_port != 0 && inner->hdr.dport != ctx->reporter_port)
		return 0;
	if (ctx->has_flowname &&
	    gmtp_hal_memcmp(ctx->flowname, inner->hdr.flowname,
			    GMTP_WIRE_FLOWNAME_LEN) != 0)
		return 0;
	return 1;
}

static enum gmtp_udp_rule check_b1(const struct gmtp_udp_pkt *pkt,
				   const struct gmtp_udp_rx_ctx *ctx)
{
	const struct gmtp_udp_opt *ch;

	if (!ctx || ctx->role != GMTP_UDP_ROLE_REPORTER || !pkt->has_inner)
		return GMTP_UDP_OK;
	if (ctx->has_connection && reporter_conn_match(ctx, &pkt->inner))
		return GMTP_UDP_OK;
	/* Unmatched traffic is accepted only as a bootstrap ELECT_REQUEST
	 * that meets every condition of spec 8.5 step 4. */
	ch = find_opt(&pkt->shim, GMTP_UDP_OPT_CHANNEL);
	if (pkt->inner.hdr.type == GMTP_WIRE_ELECT_REQUEST &&
	    ctx->from_known_relay && ch &&
	    (ctx->reporter_port == 0 ||
	     pkt->inner.hdr.dport == ctx->reporter_port) &&
	    (!ctx->has_flowname ||
	     gmtp_hal_memcmp(ctx->flowname, pkt->inner.hdr.flowname,
			     GMTP_WIRE_FLOWNAME_LEN) == 0))
		return GMTP_UDP_OK;
	return GMTP_UDP_B1;
}

enum gmtp_udp_rule gmtp_udp_receive(const uint8_t *payload, size_t len,
				    const struct gmtp_udp_rx_ctx *ctx,
				    struct gmtp_udp_pkt *out)
{
	struct gmtp_udp_shim *s;
	enum gmtp_udp_rule r;
	unsigned int i;
	size_t end;
	const struct gmtp_udp_opt *ka;
	uint32_t unimpl;
	enum gmtp_wire_err we;

	gmtp_hal_memset(out, 0, sizeof(*out));
	s = &out->shim;

	if (len < GMTP_UDP_SHIM_MIN)
		return GMTP_UDP_S1;
	if (payload[0] != GMTP_UDP_MAGIC0 || payload[1] != GMTP_UDP_MAGIC1)
		return GMTP_UDP_S2;
	s->sver = (uint8_t)(payload[2] >> 4);
	s->k = (uint8_t)((payload[2] >> 3) & 1u);
	s->c = (uint8_t)((payload[2] >> 2) & 1u);
	if (s->sver != GMTP_UDP_SVER)
		return GMTP_UDP_S3;
	if ((payload[2] & 0x03u) != 0)
		return GMTP_UDP_S4;
	if (payload[5] != 0)
		return GMTP_UDP_S5;
	s->shim_len_words = payload[3];
	s->shim_len = (size_t)s->shim_len_words * 4u;
	s->profile = payload[4];
	s->checksum = ld16be(payload + 6);
	if (s->shim_len_words < 2 || s->shim_len > len)
		return GMTP_UDP_S6;
	if (s->c == 0)
		return GMTP_UDP_S7;
	if (s->checksum == 0 || gmtp_wire_inet_csum(payload, len) != 0)
		return GMTP_UDP_S8;
	if ((s->k && s->profile != 0) || (!s->k && s->profile == 0))
		return GMTP_UDP_S9;
	if (!s->k && s->profile != GMTP_UDP_PROFILE_1)
		return GMTP_UDP_S10;

	s->inner_off = s->shim_len;
	s->inner_len = len - s->shim_len;
	end = s->shim_len;
	r = parse_options(payload, end, s);
	if (r != GMTP_UDP_OK)
		return r;
	for (i = 0; i < s->nopts; i++) {
		r = check_opt_value(&s->opts[i]);
		if (r != GMTP_UDP_OK)
			return r;
	}

	if (s->k) {
		ka = find_opt(s, GMTP_UDP_OPT_KEEPALIVE);
		if (!ka)
			return GMTP_UDP_O6;
		if (ka->val_len >= 8 && ka->val[0] == GMTP_UDP_KA_PROBE) {
			uint16_t sz = ld16be(ka->val + 6);

			if (sz != 0 && sz != (uint16_t)len)
				return GMTP_UDP_O7;
		}
		if (ka->val_len >= 1 && ka->val[0] == GMTP_UDP_KA_PROBE_ACK &&
		    s->inner_len != 0)
			return GMTP_UDP_O7;
		r = check_o5(out, 1, ctx);
		if (r != GMTP_UDP_OK)
			return r;
		return GMTP_UDP_OK;
	}

	/* Inner packet, K = 0. */
	if (s->inner_len < GMTP_WIRE_FIXED_LEN)
		return GMTP_UDP_P1;
	if ((payload[s->inner_off] & 0x3u) >= 2)
		return GMTP_UDP_P2;
	if ((((payload[s->inner_off] >> 2) & 0x1fu) > 20))
		return GMTP_UDP_P3;
	if (!gmtp_wire_fixed_padding_ok(payload + s->inner_off, s->inner_len))
		return GMTP_UDP_P4;
	we = gmtp_wire_parse(payload + s->inner_off, s->inner_len, &out->inner);
	if (we == GMTP_WIRE_ETYPE)
		return GMTP_UDP_P3;
	if (we == GMTP_WIRE_ESHORT)
		return GMTP_UDP_P1;
	if (we == GMTP_WIRE_EHDRLEN)
		return GMTP_UDP_P5;
	if (we == GMTP_WIRE_ENRELAYS || we == GMTP_WIRE_ERELAYLEN)
		return GMTP_UDP_P6;
	if (we != GMTP_WIRE_OK)
		return GMTP_UDP_P5;
	out->has_inner = 1;

	r = check_o5(out, 0, ctx);
	if (r != GMTP_UDP_OK)
		return r;
	r = check_a1(out, payload + s->inner_off);
	if (r != GMTP_UDP_OK)
		return r;

	unimpl = ctx ? ctx->unimplemented : GMTP_UDP_UNIMPL_DEFAULT;
	if (unimpl == 0)
		unimpl = GMTP_UDP_UNIMPL_DEFAULT;
	/* A context may set unimplemented to ~0u to mean "use default"? No:
	 * 0 means default. To implement all types, pass a sentinel... use
	 * unimplemented == 0 as default, and allow a ctx flag later.
	 * Tests that want all types can set unimplemented to 0xffffffff? We'll
	 * treat 0 as default only. Callers that implement everything set
	 * unimplemented to a value with the high bit? Simpler: if ctx is NULL
	 * use default; if ctx->unimplemented is used as-is when ctx non-NULL,
	 * and we document that 0 means "implement all" when ctx is provided
	 * with a special... The comment in the header said 0 = use default.
	 *
	 * For vectors, default endpoint uses P7 for types 2,11,12,13.
	 * ctx-less calls use the default. Fine.
	 */
	if (!ctx)
		unimpl = GMTP_UDP_UNIMPL_DEFAULT;
	else if (ctx->unimplemented)
		unimpl = ctx->unimplemented;
	else
		unimpl = GMTP_UDP_UNIMPL_DEFAULT;
	if (out->inner.hdr.type < 32 && (unimpl & (1u << out->inner.hdr.type)))
		return GMTP_UDP_P7;

	r = check_r1(out, ctx);
	if (r != GMTP_UDP_OK)
		return r;
	r = check_b1(out, ctx);
	if (r != GMTP_UDP_OK)
		return r;
	return GMTP_UDP_OK;
}
