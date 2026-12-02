/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Unit tests and a batch driver for the GMTP-over-UDP Profile 1 framing.
 *
 *   test_udp                  run the built-in unit tests
 *   test_udp batch FILE       one case per line (see tools/check-udp-core.py)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gmtp_test.h"
#include "gmtp_udp.h"

static int hexval(int c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}


static char *next_field(char **sp)
{
	char *s = *sp, *out;

	if (!s || !*s)
		return 0;
	out = s;
	while (*s && *s != '\t' && *s != '\n' && *s != '\r')
		s++;
	if (*s) {
		*s = 0;
		s++;
		while (*s == '\t' || *s == '\n' || *s == '\r')
			s++;
	}
	*sp = s;
	return out;
}

static size_t parse_hex(const char *s, uint8_t *out, size_t cap)
{
	size_t n = 0;

	while (s[0] && s[1] && n < cap) {
		int hi = hexval((unsigned char)s[0]), lo = hexval((unsigned char)s[1]);
		if (hi < 0 || lo < 0)
			break;
		out[n++] = (uint8_t)(hi << 4 | lo);
		s += 2;
	}
	return n;
}

GMTP_TEST(test_udp_request_roundtrip)
{
	struct gmtp_wire_pkt p;
	struct gmtp_udp_pkt u;
	uint8_t inner[64], datagram[128];
	size_t ni, nd;
	enum gmtp_udp_rule r;

	memset(&p, 0, sizeof(p));
	p.hdr.version = 1;
	p.hdr.type = GMTP_WIRE_REQUEST;
	p.hdr.hdrlen = GMTP_WIRE_FIXED_LEN;
	p.hdr.sport = 49200;
	p.hdr.dport = 2000;
	p.hdr.seq = 1;
	p.hdr.transm_r = 125000;
	ni = gmtp_wire_build(&p, inner, sizeof(inner));
	GMTP_CHECK_EQ_U(ni, GMTP_WIRE_FIXED_LEN);
	nd = gmtp_udp_build(0, GMTP_UDP_PROFILE_1, 0, 0, inner, ni, datagram, sizeof(datagram));
	GMTP_CHECK(nd == ni + 8);
	GMTP_CHECK_EQ_U(datagram[0], 0x0e);
	GMTP_CHECK_EQ_U(datagram[1], 0x47);
	GMTP_CHECK(gmtp_wire_inet_csum(datagram, nd) == 0);
	r = gmtp_udp_receive(datagram, nd, 0, &u);
	GMTP_CHECK_EQ_U(r, GMTP_UDP_OK);
	GMTP_CHECK(u.has_inner);
	GMTP_CHECK_EQ_U(u.inner.hdr.type, GMTP_WIRE_REQUEST);
	GMTP_CHECK_EQ_U(u.inner.hdr.sport, 49200);
	GMTP_CHECK_EQ_U(u.inner.hdr.seq, 1);
}

GMTP_TEST(test_udp_rules_s1_s8)
{
	struct gmtp_udp_pkt u;
	uint8_t buf[16];
	uint8_t inner[36], dgram[64];
	struct gmtp_wire_pkt p;
	size_t n;

	memset(buf, 0, sizeof(buf));
	GMTP_CHECK_EQ_U(gmtp_udp_receive(buf, 7, 0, &u), GMTP_UDP_S1);
	buf[0] = 0x0e;
	buf[1] = 0x00;
	GMTP_CHECK_EQ_U(gmtp_udp_receive(buf, 8, 0, &u), GMTP_UDP_S2);

	memset(&p, 0, sizeof(p));
	p.hdr.version = 1;
	p.hdr.type = GMTP_WIRE_CLOSE;
	p.hdr.hdrlen = 36;
	n = gmtp_wire_build(&p, inner, sizeof(inner));
	n = gmtp_udp_build(0, 1, 0, 0, inner, n, dgram, sizeof(dgram));
	dgram[6] ^= 0xff; /* break checksum */
	GMTP_CHECK_EQ_U(gmtp_udp_receive(dgram, n, 0, &u), GMTP_UDP_S8);

	n = gmtp_udp_build(0, 1, 0, 0, inner, 36, dgram, sizeof(dgram));
	dgram[2] &= (uint8_t)~0x04; /* C = 0 */
	/* checksum no longer matches either, but S7 is first */
	GMTP_CHECK_EQ_U(gmtp_udp_receive(dgram, n, 0, &u), GMTP_UDP_S7);
}

GMTP_TEST(test_udp_keepalive)
{
	struct gmtp_udp_pkt u;
	uint8_t opts[8] = { 0x02, 0x0a, 0x00, 0x00, 0, 0, 0, 0 };
	/* KEEPALIVE length 10: type, len, kind, rsv, nonce(4), size(2) = 10, need 2 more */
	uint8_t ka[12];
	uint8_t dgram[32];
	size_t n;
	enum gmtp_udp_rule r;

	memset(ka, 0, sizeof(ka));
	ka[0] = GMTP_UDP_OPT_KEEPALIVE;
	ka[1] = 10;
	/* kind=0, reserved=0, nonce=0, size=0 already */
	/* pad 2 bytes so options are multiple of 4: 10 is not multiple of 4? 10+2=12, but
	 * shim is 8+options, options must be multiple of 4. 10 is not. Need PADN or PAD1s.
	 * 10 + 2 PAD1 = 12, 12 % 4 == 0. */
	ka[10] = GMTP_UDP_OPT_PAD1;
	ka[11] = GMTP_UDP_OPT_PAD1;
	n = gmtp_udp_build(1, 0, ka, 12, 0, 0, dgram, sizeof(dgram));
	GMTP_CHECK(n == 8 + 12);
	r = gmtp_udp_receive(dgram, n, 0, &u);
	GMTP_CHECK_EQ_U(r, GMTP_UDP_OK);
	GMTP_CHECK(!u.has_inner);
	GMTP_CHECK_EQ_U(u.shim.k, 1);
	(void)opts;
}

GMTP_TEST(test_udp_rule_names)
{
	GMTP_CHECK(strcmp(gmtp_udp_rule_name(GMTP_UDP_OK), "ok") == 0);
	GMTP_CHECK(strcmp(gmtp_udp_rule_name(GMTP_UDP_S8), "S8") == 0);
	GMTP_CHECK(strcmp(gmtp_udp_rule_name(GMTP_UDP_P7), "P7") == 0);
	GMTP_CHECK(strcmp(gmtp_udp_rule_name(GMTP_UDP_B1), "B1") == 0);
}

static int run_units(void)
{
	GMTP_RUN(test_udp_request_roundtrip);
	GMTP_RUN(test_udp_rules_s1_s8);
	GMTP_RUN(test_udp_keepalive);
	GMTP_RUN(test_udp_rule_names);
	return GMTP_TEST_SUMMARY();
}

static int parse_ipv4(const char *s, uint8_t addr[4], uint16_t *port)
{
	unsigned a, b, c, d, p;

	if (sscanf(s, "%u.%u.%u.%u:%u", &a, &b, &c, &d, &p) != 5)
		return -1;
	addr[0] = (uint8_t)a;
	addr[1] = (uint8_t)b;
	addr[2] = (uint8_t)c;
	addr[3] = (uint8_t)d;
	*port = (uint16_t)p;
	return 0;
}

/* batch line: name \t expect \t rule \t hex \t role \t key=value ... */
static int run_batch(FILE *f)
{
	char line[8192];
	uint8_t buf[4096];
	int failed = 0, cases = 0;

	while (fgets(line, sizeof(line), f)) {
		char name[128], expect[16], rule[16], hex[8192], role[32];
		char *cur, *tok;
		struct gmtp_udp_rx_ctx ctx;
		struct gmtp_udp_handle handles[8];
		struct gmtp_udp_pkt pkt;
		enum gmtp_udp_rule got;
		size_t n;
		const char *got_name;
		int want_accept;

		if (line[0] == '#' || line[0] == '\n' || line[0] == '\r')
			continue;
		memset(&ctx, 0, sizeof(ctx));
		memset(handles, 0, sizeof(handles));
		name[0] = expect[0] = rule[0] = hex[0] = role[0] = 0;
		cur = line;
		tok = next_field(&cur);
		if (!tok) continue;
		snprintf(name, sizeof(name), "%s", tok);
		tok = next_field(&cur);
		if (!tok) continue;
		snprintf(expect, sizeof(expect), "%s", tok);
		tok = next_field(&cur);
		if (!tok) continue;
		snprintf(rule, sizeof(rule), "%s", tok);
		tok = next_field(&cur);
		if (!tok) continue;
		snprintf(hex, sizeof(hex), "%s", tok);
		tok = next_field(&cur);
		if (tok)
			snprintf(role, sizeof(role), "%s", tok);

		n = parse_hex(hex, buf, sizeof(buf));
		if (strcmp(role, "relay") == 0)
			ctx.role = GMTP_UDP_ROLE_RELAY;
		else if (strcmp(role, "client") == 0)
			ctx.role = GMTP_UDP_ROLE_CLIENT;
		else if (strcmp(role, "reporter") == 0)
			ctx.role = GMTP_UDP_ROLE_REPORTER;
		else if (strcmp(role, "endpoint") == 0)
			ctx.role = GMTP_UDP_ROLE_CLIENT;
		else
			ctx.role = GMTP_UDP_ROLE_NONE;

		ctx.handles = handles;
		while ((tok = next_field(&cur)) != 0) {
			if (strncmp(tok, "from=", 5) == 0) {
				if (parse_ipv4(tok + 5, ctx.src_udp_addr, &ctx.src_udp_port) == 0) {
					ctx.has_src = 1;
					ctx.src_family = 4;
				}
			} else if (strncmp(tok, "src_gmtp=", 9) == 0) {
				ctx.src_gmtp_port = (uint16_t)atoi(tok + 9);
			} else if (strncmp(tok, "reporter_port=", 14) == 0) {
				ctx.reporter_port = (uint16_t)atoi(tok + 14);
			} else if (strncmp(tok, "from_known_relay=", 17) == 0) {
				ctx.from_known_relay = (uint8_t)atoi(tok + 17);
			} else if (strncmp(tok, "has_connection=", 15) == 0) {
				ctx.has_connection = (uint8_t)atoi(tok + 15);
			} else if (strncmp(tok, "flowname=", 9) == 0) {
				parse_hex(tok + 9, ctx.flowname, 16);
				ctx.has_flowname = 1;
			} else if (strncmp(tok, "unimpl=", 7) == 0) {
				if (strcmp(tok + 7, "all") == 0)
					ctx.unimplemented = 0xffffffffu;
				else if (strcmp(tok + 7, "default") == 0)
					ctx.unimplemented = GMTP_UDP_UNIMPL_DEFAULT;
			} else if (strncmp(tok, "handle=", 7) == 0 &&
				   ctx.nhandles < 8) {
				struct gmtp_udp_handle *h = &handles[ctx.nhandles];
				unsigned hnd, gp, up, fc;
				unsigned a, b, c, d;

				/* handle=H,gmtp,ip,udp,from_client */
				if (sscanf(tok + 7, "%u,%u,%u.%u.%u.%u,%u,%u",
					   &hnd, &gp, &a, &b, &c, &d, &up, &fc) == 8) {
					h->handle = (uint16_t)hnd;
					h->gmtp_port = (uint16_t)gp;
					h->udp_addr[0] = (uint8_t)a;
					h->udp_addr[1] = (uint8_t)b;
					h->udp_addr[2] = (uint8_t)c;
					h->udp_addr[3] = (uint8_t)d;
					h->udp_port = (uint16_t)up;
					h->family = 4;
					h->from_client = (uint8_t)fc;
					ctx.nhandles++;
				}
			}
		}

		got = gmtp_udp_receive(buf, n, (ctx.role || ctx.nhandles ||
						ctx.has_src || ctx.has_flowname)
					       ? &ctx : 0, &pkt);
		got_name = gmtp_udp_rule_name(got);
		want_accept = (strcmp(expect, "accept") == 0);
		cases++;
		if (want_accept) {
			if (got != GMTP_UDP_OK) {
				printf("FAIL %s: expected accept, got %s\n", name, got_name);
				failed++;
			}
		} else {
			if (got == GMTP_UDP_OK) {
				printf("FAIL %s: expected discard %s, got accept\n", name, rule);
				failed++;
			} else if (rule[0] && strcmp(rule, "-") != 0 &&
				   strcmp(got_name, rule) != 0) {
				printf("FAIL %s: expected %s, got %s\n", name, rule, got_name);
				failed++;
			}
		}
	}
	printf("# udp batch: %d cases, %d failed\n", cases, failed);
	return failed ? 1 : 0;
}

int main(int argc, char **argv)
{
	if (argc >= 2 && strcmp(argv[1], "batch") == 0) {
		FILE *f = stdin;

		if (argc >= 3) {
			f = fopen(argv[2], "r");
			if (!f) {
				perror(argv[2]);
				return 2;
			}
		}
		return run_batch(f);
	}
	return run_units();
}
