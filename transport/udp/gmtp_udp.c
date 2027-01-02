/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * gmtp_udp.c - GMTP-over-UDP shim and receive procedure (spec sections 4
 * and 5.4). Rule ids match the golden vectors in
 * tests/vectors/gmtp-over-udp/.
 */
#include "gmtp_udp.h"
#include "gmtp/cc.h"
#include "gmtp/proto.h"
#include "gmtp/hash.h"
#include "gmtp/addr.h"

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
	case GMTP_UDP_OPT_CC:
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
			unsigned int bit = typ;
			if (typ == GMTP_UDP_OPT_ORIGIN)
				bit = 16u;
			else if (typ == GMTP_UDP_OPT_CC)
				bit = 17u;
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
	case GMTP_UDP_OPT_CC: {
		const uint8_t *elems;
		size_t elen;

		if (o->length < 4 || o->val_len < 2)
			return GMTP_UDP_O4;
		if (gmtp_cc_wire_parse_udp_opt(o->val, o->val_len, &elems, &elen) < 0)
			return GMTP_UDP_O4;
		return GMTP_UDP_OK;
	}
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
		case GMTP_UDP_OPT_CC:
			if (!(itype == GMTP_WIRE_REQUEST ||
			      itype == GMTP_WIRE_REGISTER ||
			      itype == GMTP_WIRE_REQUESTNOTIFY ||
			      itype == GMTP_WIRE_REGISTER_REPLY ||
			      itype == GMTP_WIRE_ACK ||
			      itype == GMTP_WIRE_FEEDBACK))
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
	unsigned int naddr6 = 0;

	if (!pkt->has_inner)
		return GMTP_UDP_OK;
	for (i = 0; i < pkt->shim.nopts; i++) {
		const struct gmtp_udp_opt *o = &pkt->shim.opts[i];
		uint8_t fid, idx, typ;
		const uint8_t *field;

		if (o->type != GMTP_UDP_OPT_ADDR6)
			continue;
		if (o->val_len < 18)
			return GMTP_UDP_A1;
		naddr6++;
		if (naddr6 > GMTP_UDP_MAX_ADDR6)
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
		for (j = 0; j < i; j++) {
			const struct gmtp_udp_opt *prev = &pkt->shim.opts[j];

			if (prev->type == GMTP_UDP_OPT_ADDR6 && prev->val_len >= 18 &&
			    prev->val[0] == fid && prev->val[1] == idx)
				return GMTP_UDP_A1;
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
	if ((((payload[s->inner_off] >> 2) & 0x1fu) > GMTP_UDP_MAX_TYPE))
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

size_t gmtp_udp_opt_pad(uint8_t *opts, size_t len, size_t cap)
{
	size_t need = (4u - (len & 3u)) & 3u;
	size_t i;

	if (need == 0)
		return len;
	if (!opts || len + need > cap)
		return 0;
	if (need == 1) {
		opts[len] = GMTP_UDP_OPT_PAD1;
	} else {
		opts[len] = GMTP_UDP_OPT_PADN;
		opts[len + 1] = (uint8_t)need;
		for (i = 2; i < need; i++)
			opts[len + i] = 0;
	}
	return len + need;
}

static size_t opt_room(uint8_t *opts, size_t len, size_t cap, size_t need)
{
	if (!opts || need == 0 || len + need > cap)
		return 0;
	return 1;
}

size_t gmtp_udp_opt_append_addr6(uint8_t *opts, size_t len, size_t cap,
				 uint8_t field_id, uint8_t index,
				 const uint8_t ip[16])
{
	if (!ip || field_id == 0 || field_id == 3 || field_id > 5)
		return 0;
	if (!opt_room(opts, len, cap, 20))
		return 0;
	opts[len] = GMTP_UDP_OPT_ADDR6;
	opts[len + 1] = 20;
	opts[len + 2] = field_id;
	opts[len + 3] = index;
	gmtp_hal_memcpy(opts + len + 4, ip, 16);
	return len + 20;
}

static size_t append_family_addr(uint8_t *opts, size_t len, size_t cap,
				 uint8_t typ, const struct gmtp_hal_addr *addr,
				 uint8_t extra0, uint8_t extra1, int have_port,
				 uint16_t port)
{
	struct gmtp_hal_addr c;
	size_t alen, need;

	if (!addr)
		return 0;
	gmtp_addr_canonical(&c, addr);
	if (c.family == GMTP_HAL_AF_INET4)
		alen = 4;
	else if (c.family == GMTP_HAL_AF_INET6)
		alen = 16;
	else
		return 0;
	need = 2u + 2u + alen; /* Type+Length + family + extra + address */
	if (have_port)
		need += 2u; /* UDP port */
	if (have_port && port == 0)
		return 0;
	if (!opt_room(opts, len, cap, need))
		return 0;
	opts[len] = typ;
	opts[len + 1] = (uint8_t)need;
	opts[len + 2] = c.family;
	if (have_port) {
		opts[len + 3] = extra0; /* reserved, must be 0 */
		st16be(opts + len + 4, port);
		gmtp_hal_memcpy(opts + len + 6, c.bytes, alen);
	} else {
		opts[len + 3] = extra1; /* ORIGIN IP protocol */
		gmtp_hal_memcpy(opts + len + 4, c.bytes, alen);
	}
	return len + need;
}

size_t gmtp_udp_opt_append_target(uint8_t *opts, size_t len, size_t cap,
				  const struct gmtp_hal_addr *addr, uint16_t udp_port)
{
	return append_family_addr(opts, len, cap, GMTP_UDP_OPT_TARGET, addr,
				  0, 0, 1, udp_port);
}

size_t gmtp_udp_opt_append_origin(uint8_t *opts, size_t len, size_t cap,
				  const struct gmtp_hal_addr *addr, uint8_t ipproto)
{
	if (!(ipproto == GMTP_IPPROTO_IANA ||
	      ipproto == GMTP_IPPROTO_EXPERIMENTAL ||
	      ipproto == GMTP_IPPROTO_UDP))
		return 0;
	return append_family_addr(opts, len, cap, GMTP_UDP_OPT_ORIGIN, addr,
				  ipproto, ipproto, 0, 0);
}

static int ipv4_nonzero(const uint8_t *ip)
{
	return !ipv4_is_zero(ip);
}

static void set_from_v4(struct gmtp_hal_addr *a, const uint8_t ip[4], uint8_t *has)
{
	if (ipv4_nonzero(ip)) {
		gmtp_addr_set_ipv4(a, ip);
		*has = 1;
	}
}

int gmtp_udp_collect_addrs(const struct gmtp_udp_pkt *pkt,
			   const uint8_t *inner_raw, size_t inner_raw_len,
			   struct gmtp_udp_addrs *out)
{
	unsigned int i;
	uint8_t typ;

	if (!pkt || !out)
		return GMTP_EINVAL;
	gmtp_hal_memset(out, 0, sizeof(*out));
	if (!pkt->has_inner)
		goto options;
	typ = pkt->inner.hdr.type;
	if (typ == GMTP_WIRE_DELEGATE || typ == GMTP_WIRE_DELEGATE_REPLY)
		set_from_v4(&out->delegate, pkt->inner.v.delegate.relay.ip,
			    &out->has_delegate);
	if (typ == GMTP_WIRE_REQUESTNOTIFY)
		set_from_v4(&out->mcst, pkt->inner.v.reqnotify.mcst_addr,
			    &out->has_mcst);
	if (typ == GMTP_WIRE_REGISTER_REPLY || typ == GMTP_WIRE_ROUTE_NOTIFY) {
		uint8_t has;

		out->nrelays = pkt->inner.v.route.nrelays;
		for (i = 0; i < out->nrelays && i < GMTP_WIRE_MAX_RELAYS; i++) {
			has = 0;
			set_from_v4(&out->relays[i], pkt->inner.relays[i].ip, &has);
		}
	}
	if (typ == GMTP_WIRE_RELAYQUERY_REPLY && inner_raw &&
	    pkt->inner.payload_len >= GMTP_WIRE_RELAY_LEN &&
	    pkt->inner.payload_off + GMTP_WIRE_RELAY_LEN <= inner_raw_len)
		set_from_v4(&out->query_relay,
			    inner_raw + pkt->inner.payload_off + GMTP_WIRE_RELAY_ID_LEN,
			    &out->has_query_relay);

options:
	for (i = 0; i < pkt->shim.nopts; i++) {
		const struct gmtp_udp_opt *o = &pkt->shim.opts[i];
		uint8_t fid, idx, fam;

		if (o->type == GMTP_UDP_OPT_TARGET && o->val_len >= 4) {
			fam = o->val[0];
			out->target_udp_port = ld16be(o->val + 2);
			if (fam == 4 && o->val_len >= 6)
				gmtp_addr_set_ipv4(&out->target, o->val + 4);
			else if (fam == 6 && o->val_len >= 18)
				gmtp_addr_set_ipv6(&out->target, o->val + 4, 0);
			else
				continue;
			gmtp_addr_unmap_v4mapped(&out->target);
			out->has_target = 1;
		} else if (o->type == GMTP_UDP_OPT_ORIGIN && o->val_len >= 2) {
			fam = o->val[0];
			out->origin_proto = o->val[1];
			if (fam == 4 && o->val_len >= 6)
				gmtp_addr_set_ipv4(&out->origin, o->val + 2);
			else if (fam == 6 && o->val_len >= 18)
				gmtp_addr_set_ipv6(&out->origin, o->val + 2, 0);
			else
				continue;
			gmtp_addr_unmap_v4mapped(&out->origin);
			out->has_origin = 1;
		} else if (o->type == GMTP_UDP_OPT_ADDR6 && o->val_len >= 18) {
			fid = o->val[0];
			idx = o->val[1];
			if (fid == GMTP_UDP_ADDR6_FID_DELEGATE) {
				gmtp_addr_set_ipv6(&out->delegate, o->val + 2, 0);
				out->has_delegate = 1;
			} else if (fid == GMTP_UDP_ADDR6_FID_MCST) {
				gmtp_addr_set_ipv6(&out->mcst, o->val + 2, 0);
				out->has_mcst = 1;
			} else if (fid == GMTP_UDP_ADDR6_FID_RELAY &&
				   idx < GMTP_WIRE_MAX_RELAYS) {
				gmtp_addr_set_ipv6(&out->relays[idx], o->val + 2, 0);
				if (idx + 1u > out->nrelays)
					out->nrelays = (uint8_t)(idx + 1u);
			} else if (fid == GMTP_UDP_ADDR6_FID_QUERY) {
				gmtp_addr_set_ipv6(&out->query_relay, o->val + 2, 0);
				out->has_query_relay = 1;
			}
		}
	}
	return GMTP_OK;
}

void gmtp_udp_flow_key_init(struct gmtp_udp_flow_key *k,
			    const struct gmtp_hal_addr *remote, uint16_t remote_udp,
			    uint16_t remote_gmtp,
			    const struct gmtp_hal_addr *local, uint16_t local_udp,
			    uint16_t local_gmtp)
{
	if (!k)
		return;
	gmtp_hal_memset(k, 0, sizeof(*k));
	if (remote)
		gmtp_addr_canonical(&k->remote, remote);
	if (local)
		gmtp_addr_canonical(&k->local, local);
	k->remote_udp = remote_udp;
	k->local_udp = local_udp;
	k->remote_gmtp = remote_gmtp;
	k->local_gmtp = local_gmtp;
}

int gmtp_udp_flow_key_eq(const struct gmtp_udp_flow_key *a,
			 const struct gmtp_udp_flow_key *b)
{
	if (!a || !b)
		return 0;
	return a->remote_udp == b->remote_udp && a->local_udp == b->local_udp &&
	       a->remote_gmtp == b->remote_gmtp && a->local_gmtp == b->local_gmtp &&
	       gmtp_addr_eq(&a->remote, &b->remote) &&
	       gmtp_addr_eq(&a->local, &b->local);
}

uint32_t gmtp_udp_flow_key_hash(const struct gmtp_udp_flow_key *k)
{
	uint32_t h;
	uint8_t ports[8];

	if (!k)
		return 0;
	ports[0] = (uint8_t)(k->remote_udp >> 8);
	ports[1] = (uint8_t)k->remote_udp;
	ports[2] = (uint8_t)(k->local_udp >> 8);
	ports[3] = (uint8_t)k->local_udp;
	ports[4] = (uint8_t)(k->remote_gmtp >> 8);
	ports[5] = (uint8_t)k->remote_gmtp;
	ports[6] = (uint8_t)(k->local_gmtp >> 8);
	ports[7] = (uint8_t)k->local_gmtp;
	h = gmtp_addr_hash(&k->remote);
	h ^= gmtp_addr_hash(&k->local);
	h ^= gmtp_hash_bytes(ports, sizeof(ports));
	return h;
}

void gmtp_udp_mcast_key_init(struct gmtp_udp_mcast_key *k,
			     const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN],
			     const struct gmtp_hal_addr *group, uint16_t udp_port)
{
	if (!k)
		return;
	gmtp_hal_memset(k, 0, sizeof(*k));
	if (flowname)
		gmtp_flowname_copy(k->flowname, flowname);
	if (group)
		gmtp_addr_canonical(&k->group, group);
	k->udp_port = udp_port;
}

int gmtp_udp_mcast_key_eq(const struct gmtp_udp_mcast_key *a,
			  const struct gmtp_udp_mcast_key *b)
{
	if (!a || !b)
		return 0;
	return a->udp_port == b->udp_port &&
	       gmtp_flowname_eq(a->flowname, b->flowname) &&
	       gmtp_addr_eq(&a->group, &b->group);
}

uint32_t gmtp_udp_mcast_key_hash(const struct gmtp_udp_mcast_key *k)
{
	uint32_t h;
	uint8_t p[2];

	if (!k)
		return 0;
	p[0] = (uint8_t)(k->udp_port >> 8);
	p[1] = (uint8_t)k->udp_port;
	h = gmtp_hash_flowname(k->flowname);
	h ^= gmtp_addr_hash(&k->group);
	h ^= gmtp_hash_bytes(p, 2);
	return h;
}

void gmtp_udp_handle_set(struct gmtp_udp_handle *h, uint16_t handle,
			 uint16_t gmtp_port, uint16_t udp_port,
			 const struct gmtp_hal_addr *addr, uint8_t from_client)
{
	struct gmtp_hal_addr c;

	if (!h)
		return;
	gmtp_hal_memset(h, 0, sizeof(*h));
	h->handle = handle;
	h->gmtp_port = gmtp_port;
	h->udp_port = udp_port;
	h->from_client = from_client ? 1 : 0;
	if (!addr)
		return;
	gmtp_addr_canonical(&c, addr);
	h->family = c.family;
	if (c.family == GMTP_HAL_AF_INET6)
		gmtp_hal_memcpy(h->udp_addr, c.bytes, 16);
	else if (c.family == GMTP_HAL_AF_INET4)
		gmtp_hal_memcpy(h->udp_addr, c.bytes, 4);
}

static int handle_endpoint_eq(const struct gmtp_udp_handle *h,
			      const struct gmtp_hal_addr *src,
			      uint16_t src_udp, uint16_t src_gmtp)
{
	struct gmtp_hal_addr ha;

	if (h->gmtp_port != src_gmtp)
		return 0;
	if (h->udp_port != 0 && src_udp != 0 && h->udp_port != src_udp)
		return 0;
	if (!src || h->family == 0)
		return 1;
	gmtp_addr_clear(&ha);
	if (h->family == GMTP_HAL_AF_INET6)
		gmtp_addr_set_ipv6(&ha, h->udp_addr, 0);
	else
		gmtp_addr_set_ipv4(&ha, h->udp_addr);
	return gmtp_addr_eq(&ha, src);
}

const struct gmtp_udp_handle *gmtp_udp_handle_lookup(const struct gmtp_udp_handle *handles,
						     size_t nhandles, uint16_t handle,
						     const struct gmtp_hal_addr *src,
						     uint16_t src_udp, uint16_t src_gmtp)
{
	size_t i;

	if (!handles || handle == 0)
		return 0;
	for (i = 0; i < nhandles; i++) {
		if (handles[i].handle == handle &&
		    handle_endpoint_eq(&handles[i], src, src_udp, src_gmtp))
			return &handles[i];
	}
	return 0;
}

int gmtp_udp_channel_table_init(struct gmtp_udp_channel_table *t,
				struct gmtp_udp_handle *storage, uint32_t cap)
{
	if (!t || !storage || cap == 0)
		return GMTP_EINVAL;
	gmtp_hal_memset(t, 0, sizeof(*t));
	gmtp_hal_memset(storage, 0, (size_t)cap * sizeof(*storage));
	t->handles = storage;
	t->cap = cap;
	return GMTP_OK;
}

void gmtp_udp_channel_table_destroy(struct gmtp_udp_channel_table *t)
{
	if (!t)
		return;
	if (t->handles && t->cap)
		gmtp_hal_memset(t->handles, 0, (size_t)t->cap * sizeof(*t->handles));
	t->handles = 0;
	t->cap = 0;
	t->n = 0;
}

struct gmtp_udp_handle *gmtp_udp_channel_add(struct gmtp_udp_channel_table *t,
					     uint16_t handle, uint16_t gmtp_port,
					     uint16_t udp_port,
					     const struct gmtp_hal_addr *addr,
					     uint8_t from_client)
{
	uint32_t i;
	struct gmtp_udp_handle *slot = 0;
	const struct gmtp_udp_handle *ex;

	if (!t || !t->handles || handle == 0)
		return 0;
	ex = gmtp_udp_handle_lookup(t->handles, t->cap, handle, addr, udp_port, gmtp_port);
	if (ex)
		return (struct gmtp_udp_handle *)ex;
	for (i = 0; i < t->cap; i++) {
		if (t->handles[i].handle == 0) {
			slot = &t->handles[i];
			break;
		}
	}
	if (!slot)
		return 0;
	gmtp_udp_handle_set(slot, handle, gmtp_port, udp_port, addr, from_client);
	t->n++;
	return slot;
}

const struct gmtp_udp_handle *gmtp_udp_channel_lookup(const struct gmtp_udp_channel_table *t,
						      uint16_t handle,
						      const struct gmtp_hal_addr *src,
						      uint16_t src_udp, uint16_t src_gmtp)
{
	if (!t || !t->handles)
		return 0;
	return gmtp_udp_handle_lookup(t->handles, t->cap, handle, src, src_udp, src_gmtp);
}

int gmtp_udp_channel_remove(struct gmtp_udp_channel_table *t, uint16_t handle,
			    const struct gmtp_hal_addr *src, uint16_t src_udp,
			    uint16_t src_gmtp)
{
	const struct gmtp_udp_handle *h;
	struct gmtp_udp_handle *slot;

	h = gmtp_udp_channel_lookup(t, handle, src, src_udp, src_gmtp);
	if (!h)
		return GMTP_ENOENT;
	slot = (struct gmtp_udp_handle *)h;
	gmtp_hal_memset(slot, 0, sizeof(*slot));
	if (t->n)
		t->n--;
	return GMTP_OK;
}
