/* SPDX-License-Identifier: GPL-2.0-only */
/* Unit tests for the portable GMTP wire codec (issue #67). */
#include <string.h>

#include "gmtp_test.h"
#include "gmtp_wire.h"

static uint8_t buf[4096];
static uint8_t buf2[4096];

/* Deterministic PRNG so every platform runs the same cases. */
static uint32_t rng = 0x12345678u;
static uint32_t rnd(void)
{
	rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
	return rng;
}

static void fill_random(struct gmtp_wire_pkt *p, unsigned int type)
{
	unsigned int i;
	uint8_t *raw = (uint8_t *)&p->v;

	memset(p, 0, sizeof(*p));
	p->hdr.version = (uint8_t)(rnd() & 3);
	p->hdr.type = (uint8_t)type;
	p->hdr.server_rtt = (uint16_t)(rnd() & 0xfff);
	p->hdr.pull = (uint8_t)(rnd() & 1);
	p->hdr.relay = (uint8_t)(rnd() & 1);
	p->hdr.sport = (uint16_t)rnd();
	p->hdr.dport = (uint16_t)rnd();
	p->hdr.seq = rnd();
	p->hdr.transm_r = rnd();
	for (i = 0; i < GMTP_WIRE_FLOWNAME_LEN; i++)
		p->hdr.flowname[i] = (uint8_t)rnd();
	switch (type) {
	case GMTP_WIRE_DATA: p->v.data.tstamp = rnd(); break;
	case GMTP_WIRE_ACK: p->v.ack.orig_tstamp = rnd(); break;
	case GMTP_WIRE_DATAACK:
		p->v.dataack.tstamp = rnd(); p->v.dataack.orig_tstamp = rnd(); break;
	case GMTP_WIRE_FEEDBACK:
		p->v.feedback.orig_tstamp = rnd();
		p->v.feedback.nclients = (uint8_t)rnd(); break;
	case GMTP_WIRE_RESET:
		p->v.reset.code = (uint8_t)rnd();
		for (i = 0; i < 3; i++) p->v.reset.data[i] = (uint8_t)rnd();
		break;
	case GMTP_WIRE_REGISTER:
		for (i = 0; i < GMTP_WIRE_RELAY_ID_LEN; i++)
			p->v.reg.relay_id[i] = (uint8_t)rnd();
		break;
	case GMTP_WIRE_REGISTER_REPLY:
	case GMTP_WIRE_ROUTE_NOTIFY:
		p->v.route.ucc_type = (uint8_t)(rnd() & 3);
		p->v.route.nrelays = (uint8_t)(rnd() % (GMTP_WIRE_MAX_RELAYS + 1));
		for (i = 0; i < p->v.route.nrelays; i++) {
			unsigned int j;
			for (j = 0; j < GMTP_WIRE_RELAY_ID_LEN; j++)
				p->relays[i].id[j] = (uint8_t)rnd();
			for (j = 0; j < 4; j++)
				p->relays[i].ip[j] = (uint8_t)rnd();
		}
		break;
	case GMTP_WIRE_REQUESTNOTIFY:
		p->v.reqnotify.rn_code = (uint8_t)(rnd() & 3);
		for (i = 0; i < 4; i++) {
			p->v.reqnotify.mcst_addr[i] = (uint8_t)rnd();
			p->v.reqnotify.reporter_addr[i] = (uint8_t)rnd();
		}
		p->v.reqnotify.mcst_port = (uint16_t)rnd();
		p->v.reqnotify.reporter_port = (uint16_t)rnd();
		for (i = 0; i < GMTP_WIRE_RELAY_ID_LEN; i++)
			p->v.reqnotify.relay_id[i] = (uint8_t)rnd();
		p->v.reqnotify.max_nclients = (uint8_t)rnd();
		break;
	case GMTP_WIRE_ELECT_REQUEST:
		for (i = 0; i < GMTP_WIRE_RELAY_ID_LEN; i++)
			p->v.elect_req.relay_id[i] = (uint8_t)rnd();
		p->v.elect_req.max_nclients = (uint8_t)rnd();
		break;
	case GMTP_WIRE_ELECT_RESPONSE:
		p->v.elect_resp.code = (uint8_t)(rnd() & 3); break;
	case GMTP_WIRE_DELEGATE:
	case GMTP_WIRE_DELEGATE_REPLY:
		for (i = 0; i < GMTP_WIRE_RELAY_ID_LEN; i++)
			p->v.delegate.relay.id[i] = (uint8_t)rnd();
		for (i = 0; i < 4; i++)
			p->v.delegate.relay.ip[i] = (uint8_t)rnd();
		p->v.delegate.port = (uint16_t)rnd();
		break;
	default:
		(void)raw;
		break;
	}
	p->hdr.hdrlen = (uint16_t)gmtp_wire_needed_hdrlen(p);
}

/* sizeof() of the kernel's variable headers (include/uapi/linux/gmtp.h). */
GMTP_TEST(test_varlen_table)
{
	static const unsigned int expect[GMTP_WIRE_INVALID] = {
		0, 36, 0, 16, 2, 2, 0, 0, 4, 4, 8, 0, 0, 0, 17, 1, 0, 4, 8, 24, 24, 4
	};
	unsigned int t;

	for (t = 0; t < GMTP_WIRE_INVALID; t++) {
		GMTP_CHECK_EQ_U(gmtp_wire_varlen(t), expect[t]);
		GMTP_CHECK_EQ_U(gmtp_wire_min_hdrlen(t), 36 + expect[t]);
	}
	GMTP_CHECK_EQ_U(gmtp_wire_varlen(GMTP_WIRE_INVALID), 0);
	GMTP_CHECK_EQ_U(gmtp_wire_varlen(255), 0);
}

/* Bit packing of the first 6 bytes, checked against the x86_64 kernel struct. */
GMTP_TEST(test_fixed_header_bits)
{
	struct gmtp_wire_pkt p;
	static const uint8_t expect[6] = { 0x21, 0x00, 0x28, 0x00, 0xbc, 0x3a };

	memset(&p, 0, sizeof(p));
	p.hdr.version = 1;
	p.hdr.type = GMTP_WIRE_DATA;
	p.hdr.hdrlen = 40;
	p.hdr.server_rtt = 0xabc;
	p.hdr.pull = 1;
	p.hdr.relay = 1;
	p.hdr.sport = 0x1389;	/* 5001 */
	p.hdr.dport = 0xe258;
	p.hdr.seq = 0x01020304;
	p.hdr.transm_r = 0xa0b0c0d0;
	GMTP_CHECK_EQ_U(gmtp_wire_build(&p, buf, sizeof(buf)), 40);
	GMTP_CHECK_MEM(buf, expect, 6);
	GMTP_CHECK_EQ_U(buf[6], 0x13); GMTP_CHECK_EQ_U(buf[7], 0x89);
	GMTP_CHECK_EQ_U(buf[8], 0xe2); GMTP_CHECK_EQ_U(buf[9], 0x58);
	GMTP_CHECK_EQ_U(buf[10], 0); GMTP_CHECK_EQ_U(buf[11], 0);
	GMTP_CHECK_EQ_U(buf[12], 0x04); GMTP_CHECK_EQ_U(buf[15], 0x01);
	GMTP_CHECK_EQ_U(buf[16], 0xd0); GMTP_CHECK_EQ_U(buf[19], 0xa0);
}

GMTP_TEST(test_roundtrip_all_types)
{
	struct gmtp_wire_pkt p, q;
	unsigned int t, iter;
	size_t n;

	for (iter = 0; iter < 200; iter++) {
		for (t = 0; t < GMTP_WIRE_INVALID; t++) {
			fill_random(&p, t);
			n = gmtp_wire_build(&p, buf, sizeof(buf));
			GMTP_CHECK_EQ_U(n, p.hdr.hdrlen);
			GMTP_CHECK_EQ_U(gmtp_wire_parse(buf, n, &q), GMTP_WIRE_OK);
			GMTP_CHECK_EQ_U(q.payload_off, n);
			GMTP_CHECK_EQ_U(q.payload_len, 0);
			q.payload_off = p.payload_off;
			q.payload_len = p.payload_len;
			GMTP_CHECK(memcmp(&p.hdr, &q.hdr, sizeof(p.hdr)) == 0);
			GMTP_CHECK(gmtp_wire_build(&q, buf2, sizeof(buf2)) == n);
			GMTP_CHECK_MEM(buf, buf2, n);
		}
	}
}

GMTP_TEST(test_payload_offset)
{
	struct gmtp_wire_pkt p, q;

	fill_random(&p, GMTP_WIRE_DATA);
	GMTP_CHECK_EQ_U(gmtp_wire_build(&p, buf, sizeof(buf)), 40);
	memset(buf + 40, 0x47, 1316);	/* 7 MPEG-TS packets */
	GMTP_CHECK_EQ_U(gmtp_wire_parse(buf, 40 + 1316, &q), GMTP_WIRE_OK);
	GMTP_CHECK_EQ_U(q.payload_off, 40);
	GMTP_CHECK_EQ_U(q.payload_len, 1316);
	GMTP_CHECK_EQ_U(q.v.data.tstamp, p.v.data.tstamp);
}

/* The rules of gmtp_check_packet() (issue #7). */
GMTP_TEST(test_check_rules)
{
	struct gmtp_wire_pkt p, q;
	size_t n;

	GMTP_CHECK_EQ_U(gmtp_wire_parse(buf, 0, &q), GMTP_WIRE_ESHORT);
	GMTP_CHECK_EQ_U(gmtp_wire_parse(buf, 35, &q), GMTP_WIRE_ESHORT);

	fill_random(&p, GMTP_WIRE_DATA);
	n = gmtp_wire_build(&p, buf, sizeof(buf));
	/* Invalid types 21..31. */
	buf[0] = (uint8_t)((buf[0] & 0x83) | (GMTP_WIRE_INVALID << 2));
	GMTP_CHECK_EQ_U(gmtp_wire_parse(buf, n, &q), GMTP_WIRE_ETYPE);
	buf[0] = (uint8_t)((buf[0] & 0x83) | (31 << 2));
	GMTP_CHECK_EQ_U(gmtp_wire_parse(buf, n, &q), GMTP_WIRE_ETYPE);

	/* hdrlen below the minimum for DATA (40) and beyond the packet. */
	fill_random(&p, GMTP_WIRE_DATA);
	p.hdr.hdrlen = 40;
	n = gmtp_wire_build(&p, buf, sizeof(buf));
	buf[2] = 39;
	GMTP_CHECK_EQ_U(gmtp_wire_parse(buf, n, &q), GMTP_WIRE_EHDRLEN);
	buf[2] = 41;
	GMTP_CHECK_EQ_U(gmtp_wire_parse(buf, n, &q), GMTP_WIRE_EHDRLEN);
	GMTP_CHECK_EQ_U(gmtp_wire_parse(buf, n + 1, &q), GMTP_WIRE_OK);

	/* nrelays > 69, and hdrlen too short for nrelays. */
	fill_random(&p, GMTP_WIRE_ROUTE_NOTIFY);
	p.v.route.nrelays = 2;
	p.hdr.hdrlen = (uint16_t)gmtp_wire_needed_hdrlen(&p);
	n = gmtp_wire_build(&p, buf, sizeof(buf));
	GMTP_CHECK_EQ_U(n, 38 + 40);
	GMTP_CHECK_EQ_U(gmtp_wire_parse(buf, n, &q), GMTP_WIRE_OK);
	buf[37] = 3;
	GMTP_CHECK_EQ_U(gmtp_wire_parse(buf, n, &q), GMTP_WIRE_ERELAYLEN);
	buf[37] = 70;
	GMTP_CHECK_EQ_U(gmtp_wire_parse(buf, n, &q), GMTP_WIRE_ENRELAYS);
	buf[37] = 255;
	GMTP_CHECK_EQ_U(gmtp_wire_parse(buf, n, &q), GMTP_WIRE_ENRELAYS);
}

GMTP_TEST(test_max_relays_fit)
{
	struct gmtp_wire_pkt p, q;
	size_t n;

	fill_random(&p, GMTP_WIRE_REGISTER_REPLY);
	p.v.route.nrelays = GMTP_WIRE_MAX_RELAYS;
	p.hdr.hdrlen = (uint16_t)gmtp_wire_needed_hdrlen(&p);
	GMTP_CHECK_EQ_U(p.hdr.hdrlen, 38 + 69 * 20);
	GMTP_CHECK(p.hdr.hdrlen <= GMTP_WIRE_MAX_HDR_LEN);
	n = gmtp_wire_build(&p, buf, sizeof(buf));
	GMTP_CHECK_EQ_U(n, p.hdr.hdrlen);
	GMTP_CHECK_EQ_U(gmtp_wire_parse(buf, n, &q), GMTP_WIRE_OK);
	GMTP_CHECK_MEM(q.relays[68].ip, p.relays[68].ip, 4);
}

GMTP_TEST(test_build_rejects)
{
	struct gmtp_wire_pkt p;

	fill_random(&p, GMTP_WIRE_DATA);
	GMTP_CHECK_EQ_U(gmtp_wire_build(&p, buf, 39), 0);	/* cap */
	p.hdr.hdrlen = 39;
	GMTP_CHECK_EQ_U(gmtp_wire_build(&p, buf, sizeof(buf)), 0);
	p.hdr.hdrlen = 2048;
	GMTP_CHECK_EQ_U(gmtp_wire_build(&p, buf, sizeof(buf)), 0);
	fill_random(&p, GMTP_WIRE_DATA);
	p.hdr.type = GMTP_WIRE_INVALID;
	GMTP_CHECK_EQ_U(gmtp_wire_build(&p, buf, sizeof(buf)), 0);
	fill_random(&p, GMTP_WIRE_ROUTE_NOTIFY);
	p.v.route.nrelays = 70;
	p.hdr.hdrlen = 2000;
	GMTP_CHECK_EQ_U(gmtp_wire_build(&p, buf, sizeof(buf)), 0);
}

/* Header bit fields keep only their width (11, 12, 2, 5, 1 bits). */
GMTP_TEST(test_field_masks)
{
	struct gmtp_wire_pkt p, q;

	memset(&p, 0, sizeof(p));
	p.hdr.version = 0xff;
	p.hdr.type = GMTP_WIRE_CLOSE;
	p.hdr.hdrlen = 36;
	p.hdr.server_rtt = 0xffff;
	p.hdr.pull = 0xff;
	p.hdr.relay = 0xfe;
	GMTP_CHECK_EQ_U(gmtp_wire_build(&p, buf, sizeof(buf)), 36);
	GMTP_CHECK_EQ_U(buf[0], 0x43);	/* 3 | 16 << 2 */
	GMTP_CHECK_EQ_U(buf[5] & 0xc0, 0);
	GMTP_CHECK_EQ_U(gmtp_wire_parse(buf, 36, &q), GMTP_WIRE_OK);
	GMTP_CHECK_EQ_U(q.hdr.version, 3);
	GMTP_CHECK_EQ_U(q.hdr.server_rtt, 0xfff);
	GMTP_CHECK_EQ_U(q.hdr.pull, 1);
	GMTP_CHECK_EQ_U(q.hdr.relay, 0);
}

/* RFC 1071 section 3 example, and the IPv4 protocol rewrite (#59). */
GMTP_TEST(test_inet_csum)
{
	static const uint8_t rfc[8] = { 0x00, 0x01, 0xf2, 0x03, 0xf4, 0xf5, 0xf6, 0xf7 };
	/* 20-byte IPv4 header, proto 254, valid checksum 0x... computed below. */
	uint8_t ip[20] = { 0x45, 0x00, 0x00, 0x3c, 0x1c, 0x46, 0x40, 0x00,
			   0x40, 0xfe, 0x00, 0x00, 0x0a, 0x0a, 0x01, 0x02,
			   0x0a, 0x0a, 0x02, 0x0b };

	GMTP_CHECK_EQ_U(gmtp_wire_inet_csum(rfc, sizeof(rfc)), (uint16_t)~0xddf2);
	GMTP_CHECK_EQ_U(gmtp_wire_inet_csum(rfc, 3), (uint16_t)~(0x0001 + 0xf200));
	GMTP_CHECK_EQ_U(gmtp_wire_ipv4_set_proto(ip, sizeof(ip), 254), 0);
	GMTP_CHECK_EQ_U(gmtp_wire_inet_csum(ip, 20), 0);
	GMTP_CHECK_EQ_U(gmtp_wire_ipv4_set_proto(ip, sizeof(ip),
				GMTP_WIRE_IPPROTO_IANA), 0);
	GMTP_CHECK_EQ_U(ip[9], 100);
	GMTP_CHECK_EQ_U(gmtp_wire_inet_csum(ip, 20), 0);
	GMTP_CHECK_EQ_U(gmtp_wire_ipv4_set_proto(ip, 19, 100), -1);
	ip[0] = 0x65;
	GMTP_CHECK_EQ_U(gmtp_wire_ipv4_set_proto(ip, 20, 100), -1);
	ip[0] = 0x46;	/* ihl 24 > len */
	GMTP_CHECK_EQ_U(gmtp_wire_ipv4_set_proto(ip, 20, 100), -1);
}

GMTP_TEST(test_names)
{
	GMTP_CHECK(strcmp(gmtp_wire_type_name(GMTP_WIRE_DATA), "DATA") == 0);
	GMTP_CHECK(strcmp(gmtp_wire_type_name(GMTP_WIRE_DELEGATE_REPLY),
			  "DELEGATE_REPLY") == 0);
	GMTP_CHECK(strcmp(gmtp_wire_type_name(99), "INVALID") == 0);
	GMTP_CHECK(strcmp(gmtp_wire_strerror(GMTP_WIRE_OK), "ok") == 0);
	GMTP_CHECK(strcmp(gmtp_wire_strerror(GMTP_WIRE_EBUF), "buffer too small") == 0);
	GMTP_CHECK(strcmp(gmtp_wire_strerror((enum gmtp_wire_err)99), "unknown error") == 0);
}

int main(void)
{
	GMTP_RUN(test_varlen_table);
	GMTP_RUN(test_fixed_header_bits);
	GMTP_RUN(test_roundtrip_all_types);
	GMTP_RUN(test_payload_offset);
	GMTP_RUN(test_check_rules);
	GMTP_RUN(test_max_relays_fit);
	GMTP_RUN(test_build_rejects);
	GMTP_RUN(test_field_masks);
	GMTP_RUN(test_inet_csum);
	GMTP_RUN(test_names);
	return GMTP_TEST_SUMMARY();
}
