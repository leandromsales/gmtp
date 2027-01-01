/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * wire.c - portable Profile 1 codec. Reads and writes bytes explicitly so
 * the result is the same on every compiler, word size and endianness.
 */
#include "gmtp/wire.h"

static uint16_t ld16le(const uint8_t *b)
{
	return (uint16_t)(b[0] | ((uint16_t)b[1] << 8));
}

static uint16_t ld16be(const uint8_t *b)
{
	return (uint16_t)(((uint16_t)b[0] << 8) | b[1]);
}

static uint32_t ld32le(const uint8_t *b)
{
	return (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
	       ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static void st16le(uint8_t *b, uint16_t v)
{
	b[0] = (uint8_t)v;
	b[1] = (uint8_t)(v >> 8);
}

static void st16be(uint8_t *b, uint16_t v)
{
	b[0] = (uint8_t)(v >> 8);
	b[1] = (uint8_t)v;
}

static void st32le(uint8_t *b, uint32_t v)
{
	b[0] = (uint8_t)v;
	b[1] = (uint8_t)(v >> 8);
	b[2] = (uint8_t)(v >> 16);
	b[3] = (uint8_t)(v >> 24);
}

unsigned int gmtp_wire_varlen(unsigned int type)
{
	switch (type) {
	case GMTP_WIRE_DATA:            return 4;
	case GMTP_WIRE_DATAACK:         return 8;
	case GMTP_WIRE_ACK:             return 4;
	case GMTP_WIRE_FEEDBACK:        return 8;
	case GMTP_WIRE_REGISTER:        return 16;
	case GMTP_WIRE_REGISTER_REPLY:  return 2;
	case GMTP_WIRE_ROUTE_NOTIFY:    return 2;
	case GMTP_WIRE_REQUESTNOTIFY:   return 36;
	case GMTP_WIRE_ELECT_REQUEST:   return 17;
	case GMTP_WIRE_ELECT_RESPONSE:  return 1;
	case GMTP_WIRE_DELEGATE:
	case GMTP_WIRE_DELEGATE_REPLY:  return 24;
	case GMTP_WIRE_RESET:           return 4;
	case GMTP_WIRE_CC:              return GMTP_WIRE_CC_VAR_LEN;
	default:                        return 0;
	}
}

unsigned int gmtp_wire_min_hdrlen(unsigned int type)
{
	return GMTP_WIRE_FIXED_LEN + gmtp_wire_varlen(type);
}

static int has_relay_list(unsigned int type)
{
	return type == GMTP_WIRE_REGISTER_REPLY || type == GMTP_WIRE_ROUTE_NOTIFY;
}

unsigned int gmtp_wire_needed_hdrlen(const struct gmtp_wire_pkt *p)
{
	unsigned int n = gmtp_wire_min_hdrlen(p->hdr.type);

	if (has_relay_list(p->hdr.type))
		n += (unsigned int)p->v.route.nrelays * GMTP_WIRE_RELAY_LEN;
	if (p->hdr.type == GMTP_WIRE_CC)
		n += (unsigned int)p->v.cc.elem_len;
	if ((p->hdr.type == GMTP_WIRE_ACK || p->hdr.type == GMTP_WIRE_FEEDBACK) &&
	    p->ext_len)
		n += (unsigned int)p->ext_len;
	return n;
}

static void parse_relay(const uint8_t *b, struct gmtp_wire_relay *r)
{
	gmtp_hal_memcpy(r->id, b, GMTP_WIRE_RELAY_ID_LEN);
	gmtp_hal_memcpy(r->ip, b + GMTP_WIRE_RELAY_ID_LEN, 4);
}

static void build_relay(uint8_t *b, const struct gmtp_wire_relay *r)
{
	gmtp_hal_memcpy(b, r->id, GMTP_WIRE_RELAY_ID_LEN);
	gmtp_hal_memcpy(b + GMTP_WIRE_RELAY_ID_LEN, r->ip, 4);
}

int gmtp_wire_fixed_padding_ok(const uint8_t *buf, size_t len)
{
	if (len < GMTP_WIRE_FIXED_LEN)
		return 0;
	if ((buf[0] & 0x80u) != 0)
		return 0;
	if (buf[1] != 0)
		return 0;
	if ((buf[3] & 0xf8u) != 0)
		return 0;
	if ((buf[5] & 0xc0u) != 0)
		return 0;
	if (buf[10] != 0 || buf[11] != 0)
		return 0;
	return 1;
}

enum gmtp_wire_err gmtp_wire_parse(const uint8_t *buf, size_t len,
				   struct gmtp_wire_pkt *out)
{
	struct gmtp_wire_hdr *h = &out->hdr;
	const uint8_t *v = buf + GMTP_WIRE_FIXED_LEN;
	unsigned int min_len, i;
	uint16_t w;

	gmtp_hal_memset(out, 0, sizeof(*out));
	if (len < GMTP_WIRE_FIXED_LEN)
		return GMTP_WIRE_ESHORT;

	h->version = buf[0] & 0x3u;
	h->type = (uint8_t)((buf[0] >> 2) & 0x1fu);
	h->hdrlen = (uint16_t)(ld16le(buf + 2) & 0x7ffu);
	w = ld16le(buf + 4);
	h->server_rtt = (uint16_t)(w & 0xfffu);
	h->pull = (uint8_t)((w >> 12) & 1u);
	h->relay = (uint8_t)((w >> 13) & 1u);
	h->sport = ld16be(buf + 6);
	h->dport = ld16be(buf + 8);
	h->seq = ld32le(buf + 12);
	h->transm_r = ld32le(buf + 16);
	gmtp_hal_memcpy(h->flowname, buf + 20, GMTP_WIRE_FLOWNAME_LEN);

	if (h->type >= GMTP_WIRE_INVALID)
		return GMTP_WIRE_ETYPE;
	min_len = gmtp_wire_min_hdrlen(h->type);
	if (h->hdrlen < min_len || h->hdrlen > len)
		return GMTP_WIRE_EHDRLEN;

	switch (h->type) {
	case GMTP_WIRE_DATA:
		out->v.data.tstamp = ld32le(v);
		break;
	case GMTP_WIRE_ACK:
		out->v.ack.orig_tstamp = ld32le(v);
		if (h->hdrlen > min_len) {
			size_t el = h->hdrlen - min_len;

			if (el > sizeof(out->ext))
				el = sizeof(out->ext);
			gmtp_hal_memcpy(out->ext, v + 4, el);
			out->ext_len = el;
		}
		break;
	case GMTP_WIRE_DATAACK:
		out->v.dataack.tstamp = ld32le(v);
		out->v.dataack.orig_tstamp = ld32le(v + 4);
		break;
	case GMTP_WIRE_FEEDBACK:
		out->v.feedback.orig_tstamp = ld32le(v);
		out->v.feedback.nclients = v[4];
		if (h->hdrlen > min_len) {
			size_t el = h->hdrlen - min_len;

			if (el > sizeof(out->ext))
				el = sizeof(out->ext);
			gmtp_hal_memcpy(out->ext, v + 8, el);
			out->ext_len = el;
		}
		break;
	case GMTP_WIRE_CC:
		out->v.cc.version = v[0];
		out->v.cc.reserved = v[1];
		out->v.cc.elem_len = (uint16_t)((v[2] << 8) | v[3]);
		if (h->hdrlen < min_len + out->v.cc.elem_len)
			return GMTP_WIRE_EHDRLEN;
		{
			size_t el = out->v.cc.elem_len;

			if (el > sizeof(out->ext))
				el = sizeof(out->ext);
			if (el)
				gmtp_hal_memcpy(out->ext, v + 4, el);
			out->ext_len = el;
		}
		break;
	case GMTP_WIRE_RESET:
		out->v.reset.code = v[0];
		gmtp_hal_memcpy(out->v.reset.data, v + 1, 3);
		break;
	case GMTP_WIRE_REGISTER:
		gmtp_hal_memcpy(out->v.reg.relay_id, v, GMTP_WIRE_RELAY_ID_LEN);
		break;
	case GMTP_WIRE_REGISTER_REPLY:
	case GMTP_WIRE_ROUTE_NOTIFY:
		out->v.route.ucc_type = v[0] & 0x3u;
		out->v.route.nrelays = v[1];
		if (out->v.route.nrelays > GMTP_WIRE_MAX_RELAYS)
			return GMTP_WIRE_ENRELAYS;
		if (h->hdrlen < min_len + (unsigned int)out->v.route.nrelays *
				GMTP_WIRE_RELAY_LEN)
			return GMTP_WIRE_ERELAYLEN;
		for (i = 0; i < out->v.route.nrelays; i++)
			parse_relay(buf + min_len + i * GMTP_WIRE_RELAY_LEN,
				    &out->relays[i]);
		break;
	case GMTP_WIRE_REQUESTNOTIFY:
		out->v.reqnotify.rn_code = v[0] & 0x3u;
		gmtp_hal_memcpy(out->v.reqnotify.mcst_addr, v + 4, 4);
		out->v.reqnotify.mcst_port = ld16be(v + 8);
		gmtp_hal_memcpy(out->v.reqnotify.relay_id, v + 10,
				GMTP_WIRE_RELAY_ID_LEN);
		gmtp_hal_memcpy(out->v.reqnotify.reporter_addr, v + 28, 4);
		out->v.reqnotify.reporter_port = ld16be(v + 32);
		out->v.reqnotify.max_nclients = v[34];
		break;
	case GMTP_WIRE_ELECT_REQUEST:
		gmtp_hal_memcpy(out->v.elect_req.relay_id, v,
				GMTP_WIRE_RELAY_ID_LEN);
		out->v.elect_req.max_nclients = v[16];
		break;
	case GMTP_WIRE_ELECT_RESPONSE:
		out->v.elect_resp.code = v[0] & 0x3u;
		break;
	case GMTP_WIRE_DELEGATE:
	case GMTP_WIRE_DELEGATE_REPLY:
		parse_relay(v, &out->v.delegate.relay);
		out->v.delegate.port = ld16be(v + 20);
		break;
	default:
		break;
	}
	out->payload_off = h->hdrlen;
	out->payload_len = len - h->hdrlen;
	return GMTP_WIRE_OK;
}

size_t gmtp_wire_build(const struct gmtp_wire_pkt *p, uint8_t *buf, size_t cap)
{
	const struct gmtp_wire_hdr *h = &p->hdr;
	uint8_t *v = buf + GMTP_WIRE_FIXED_LEN;
	unsigned int i, min_len;

	if (h->type >= GMTP_WIRE_INVALID || h->hdrlen > GMTP_WIRE_MAX_HDR_LEN ||
	    h->hdrlen > cap || h->hdrlen < gmtp_wire_needed_hdrlen(p) ||
	    (has_relay_list(h->type) && p->v.route.nrelays > GMTP_WIRE_MAX_RELAYS))
		return 0;
	min_len = gmtp_wire_min_hdrlen(h->type);
	gmtp_hal_memset(buf, 0, h->hdrlen);

	buf[0] = (uint8_t)((h->version & 0x3u) | ((h->type & 0x1fu) << 2));
	st16le(buf + 2, (uint16_t)(h->hdrlen & 0x7ffu));
	st16le(buf + 4, (uint16_t)((h->server_rtt & 0xfffu) |
			((uint16_t)(h->pull & 1u) << 12) |
			((uint16_t)(h->relay & 1u) << 13)));
	st16be(buf + 6, h->sport);
	st16be(buf + 8, h->dport);
	st32le(buf + 12, h->seq);
	st32le(buf + 16, h->transm_r);
	gmtp_hal_memcpy(buf + 20, h->flowname, GMTP_WIRE_FLOWNAME_LEN);

	switch (h->type) {
	case GMTP_WIRE_DATA:
		st32le(v, p->v.data.tstamp);
		break;
	case GMTP_WIRE_ACK:
		st32le(v, p->v.ack.orig_tstamp);
		break;
	case GMTP_WIRE_DATAACK:
		st32le(v, p->v.dataack.tstamp);
		st32le(v + 4, p->v.dataack.orig_tstamp);
		break;
	case GMTP_WIRE_FEEDBACK:
		st32le(v, p->v.feedback.orig_tstamp);
		v[4] = p->v.feedback.nclients;
		break;
	case GMTP_WIRE_RESET:
		v[0] = p->v.reset.code;
		gmtp_hal_memcpy(v + 1, p->v.reset.data, 3);
		break;
	case GMTP_WIRE_REGISTER:
		gmtp_hal_memcpy(v, p->v.reg.relay_id, GMTP_WIRE_RELAY_ID_LEN);
		break;
	case GMTP_WIRE_REGISTER_REPLY:
	case GMTP_WIRE_ROUTE_NOTIFY:
		v[0] = p->v.route.ucc_type & 0x3u;
		v[1] = p->v.route.nrelays;
		for (i = 0; i < p->v.route.nrelays; i++)
			build_relay(buf + min_len + i * GMTP_WIRE_RELAY_LEN,
				    &p->relays[i]);
		break;
	case GMTP_WIRE_REQUESTNOTIFY:
		v[0] = p->v.reqnotify.rn_code & 0x3u;
		gmtp_hal_memcpy(v + 4, p->v.reqnotify.mcst_addr, 4);
		st16be(v + 8, p->v.reqnotify.mcst_port);
		gmtp_hal_memcpy(v + 10, p->v.reqnotify.relay_id,
				GMTP_WIRE_RELAY_ID_LEN);
		gmtp_hal_memcpy(v + 28, p->v.reqnotify.reporter_addr, 4);
		st16be(v + 32, p->v.reqnotify.reporter_port);
		v[34] = p->v.reqnotify.max_nclients;
		break;
	case GMTP_WIRE_ELECT_REQUEST:
		gmtp_hal_memcpy(v, p->v.elect_req.relay_id,
				GMTP_WIRE_RELAY_ID_LEN);
		v[16] = p->v.elect_req.max_nclients;
		break;
	case GMTP_WIRE_ELECT_RESPONSE:
		v[0] = p->v.elect_resp.code & 0x3u;
		break;
	case GMTP_WIRE_DELEGATE:
	case GMTP_WIRE_DELEGATE_REPLY:
		build_relay(v, &p->v.delegate.relay);
		st16be(v + 20, p->v.delegate.port);
		break;
	case GMTP_WIRE_CC:
		v[0] = p->v.cc.version ? p->v.cc.version : 1;
		v[1] = p->v.cc.reserved;
		st16be(v + 2, p->v.cc.elem_len);
		if (p->ext_len)
			gmtp_hal_memcpy(v + 4, p->ext, p->ext_len);
		break;
	default:
		break;
	}
	if ((h->type == GMTP_WIRE_ACK || h->type == GMTP_WIRE_FEEDBACK) &&
	    p->ext_len) {
		unsigned int off = gmtp_wire_varlen(h->type);

		gmtp_hal_memcpy(v + off, p->ext, p->ext_len);
	}
	return h->hdrlen;
}

static const char *const gmtp_wire_type_names[] = {
	"REQUEST", "REQUESTNOTIFY", "RESPONSE", "REGISTER", "REGISTER_REPLY",
	"ROUTE_NOTIFY", "RELAYQUERY", "RELAYQUERY_REPLY", "DATA", "ACK",
	"DATAACK", "MEDIADESC", "DATAPULL_REQUEST", "DATAPULL_RESPONSE",
	"ELECT_REQUEST", "ELECT_RESPONSE", "CLOSE", "RESET", "FEEDBACK",
	"DELEGATE", "DELEGATE_REPLY", "CC"
};

const char *gmtp_wire_type_name(unsigned int type)
{
	return type < GMTP_WIRE_INVALID ? gmtp_wire_type_names[type] : "INVALID";
}

const char *gmtp_wire_strerror(enum gmtp_wire_err err)
{
	switch (err) {
	case GMTP_WIRE_OK:          return "ok";
	case GMTP_WIRE_ESHORT:      return "shorter than the fixed header";
	case GMTP_WIRE_ETYPE:       return "invalid packet type";
	case GMTP_WIRE_EHDRLEN:     return "invalid header length";
	case GMTP_WIRE_ENRELAYS:    return "too many relays";
	case GMTP_WIRE_ERELAYLEN:   return "header too short for the relay list";
	case GMTP_WIRE_EBUF:        return "buffer too small";
	}
	return "unknown error";
}

uint16_t gmtp_wire_inet_sum(const uint8_t *buf, size_t len)
{
	uint32_t sum = 0;
	size_t i;

	for (i = 0; i + 1 < len; i += 2)
		sum += ld16be(buf + i);
	if (len & 1u)
		sum += (uint32_t)buf[len - 1] << 8;
	while (sum >> 16)
		sum = (sum & 0xffffu) + (sum >> 16);
	return (uint16_t)sum;
}

uint16_t gmtp_wire_inet_csum(const uint8_t *buf, size_t len)
{
	return (uint16_t)~gmtp_wire_inet_sum(buf, len);
}

int gmtp_wire_ipv4_set_proto(uint8_t *iph, size_t len, uint8_t proto)
{
	size_t ihl;

	if (len < 20 || (iph[0] >> 4) != 4)
		return -1;
	ihl = (size_t)(iph[0] & 0xfu) * 4u;
	if (ihl < 20 || ihl > len)
		return -1;
	iph[9] = proto;
	iph[10] = 0;
	iph[11] = 0;
	st16be(iph + 10, gmtp_wire_inet_csum(iph, ihl));
	return 0;
}

int gmtp_wire_ipv6_set_nexthdr(uint8_t *ip6, size_t len, uint8_t nexthdr)
{
	if (!ip6 || len < 40 || (ip6[0] >> 4) != 6)
		return -1;
	ip6[6] = nexthdr;
	return 0;
}
