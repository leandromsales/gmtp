/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Golden-vector tests (issue #67): GMTP packets captured from the Linux
 * kernel GMTP (the .hex files in tests/vectors) must parse to the fields recorded in
 * the file, rebuild byte for byte, and keep a valid IPv4 checksum after
 * the 254 -> 100 protocol rewrite of issue #59.
 *
 * Usage: test_vectors FILE.hex [FILE.hex ...]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gmtp_test.h"
#include "gmtp_wire.h"

#define MAX_LINE 8192

struct vector {
	const char *path;
	char expect[MAX_LINE];
	uint8_t ip[64];
	size_t ip_len;
	uint8_t gmtp[2048];
	size_t gmtp_len;
};

static int hexval(int c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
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

static int load(struct vector *v, const char *path)
{
	static char line[MAX_LINE];
	FILE *f = fopen(path, "r");

	if (!f)
		return -1;
	memset(v, 0, sizeof(*v));
	v->path = path;
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (strncmp(line, "# expect: ", 10) == 0) {
			snprintf(v->expect, sizeof(v->expect), "%s", line + 10);
		} else if (strncmp(line, "ip: ", 4) == 0) {
			v->ip_len = parse_hex(line + 4, v->ip, sizeof(v->ip));
		} else if (strncmp(line, "gmtp: ", 6) == 0) {
			v->gmtp_len = parse_hex(line + 6, v->gmtp, sizeof(v->gmtp));
		}
	}
	fclose(f);
	return (v->ip_len >= 20 && v->gmtp_len >= GMTP_WIRE_FIXED_LEN) ? 0 : -1;
}

/* Value of key=... in the expect line, or -1 if the key is missing. */
static long long expect_num(const struct vector *v, const char *key)
{
	char pat[64];
	const char *p;

	snprintf(pat, sizeof(pat), "%s=", key);
	for (p = v->expect; (p = strstr(p, pat)) != NULL; p++)
		if (p == v->expect || p[-1] == ' ')
			return strtoll(p + strlen(pat), NULL, 10);
	return -1;
}

static int expect_hex(const struct vector *v, const char *key, uint8_t *out, size_t n)
{
	char pat[64];
	const char *p;

	snprintf(pat, sizeof(pat), " %s=", key);
	p = strstr(v->expect, pat);
	if (!p)
		return -1;
	return parse_hex(p + strlen(pat), out, n) == n ? 0 : -1;
}

static unsigned int types_seen;
static int nvectors;

static void check_vector(const struct vector *v)
{
	struct gmtp_wire_pkt p;
	uint8_t rebuilt[2048], ip[64], flow[16];
	enum gmtp_wire_err err;
	long long e;
	size_t n, i;

	err = gmtp_wire_parse(v->gmtp, v->gmtp_len, &p);
	if (err != GMTP_WIRE_OK) {
		GMTP_FAIL_AT(v->path, 0, "parse failed: %s", gmtp_wire_strerror(err));
		return;
	}
	types_seen |= 1u << p.hdr.type;
	GMTP_CHECK_EQ_U(p.hdr.version, expect_num(v, "version"));
	GMTP_CHECK_EQ_U(p.hdr.type, expect_num(v, "type"));
	GMTP_CHECK_EQ_U(p.hdr.hdrlen, expect_num(v, "hdrlen"));
	GMTP_CHECK_EQ_U(p.hdr.server_rtt, expect_num(v, "server_rtt"));
	GMTP_CHECK_EQ_U(p.hdr.pull, expect_num(v, "pull"));
	GMTP_CHECK_EQ_U(p.hdr.relay, expect_num(v, "relay"));
	GMTP_CHECK_EQ_U(p.hdr.sport, expect_num(v, "sport"));
	GMTP_CHECK_EQ_U(p.hdr.dport, expect_num(v, "dport"));
	GMTP_CHECK_EQ_U(p.hdr.seq, expect_num(v, "seq"));
	GMTP_CHECK_EQ_U(p.hdr.transm_r, expect_num(v, "transm_r"));
	GMTP_CHECK(expect_hex(v, "flowname", flow, sizeof(flow)) == 0);
	GMTP_CHECK_MEM(p.hdr.flowname, flow, sizeof(flow));
	if ((e = expect_num(v, "nrelays")) >= 0) {
		GMTP_CHECK_EQ_U(p.v.route.nrelays, e);
		GMTP_CHECK_EQ_U(p.v.route.ucc_type, expect_num(v, "ucc_type"));
	}
	if ((e = expect_num(v, "max_nclients")) >= 0 && p.hdr.type == GMTP_WIRE_REQUESTNOTIFY) {
		GMTP_CHECK_EQ_U(p.v.reqnotify.max_nclients, e);
		GMTP_CHECK_EQ_U(p.v.reqnotify.rn_code, expect_num(v, "rn_code"));
		GMTP_CHECK_EQ_U(p.v.reqnotify.mcst_port, expect_num(v, "mcst_port"));
		GMTP_CHECK_EQ_U(p.v.reqnotify.reporter_port, expect_num(v, "reporter_port"));
	}
	if ((e = expect_num(v, "nclients")) >= 0)
		GMTP_CHECK_EQ_U(p.v.feedback.nclients, e);
	if ((e = expect_num(v, "reset_code")) >= 0)
		GMTP_CHECK_EQ_U(p.v.reset.code, e);

	/* The kernel zeroes the header before filling it: rebuild is exact. */
	n = gmtp_wire_build(&p, rebuilt, sizeof(rebuilt));
	GMTP_CHECK_EQ_U(n, p.hdr.hdrlen);
	GMTP_CHECK_MEM(rebuilt, v->gmtp, n);

	/* IPv4 header: valid checksum as captured, and after 254 -> 100. */
	GMTP_CHECK_EQ_U(gmtp_wire_inet_csum(v->ip, v->ip_len), 0);
	GMTP_CHECK(v->ip[9] == GMTP_WIRE_IPPROTO_EXPERIMENTAL ||
		   v->ip[9] == GMTP_WIRE_IPPROTO_IANA);
	memcpy(ip, v->ip, v->ip_len);
	GMTP_CHECK_EQ_U(gmtp_wire_ipv4_set_proto(ip, v->ip_len, GMTP_WIRE_IPPROTO_IANA), 0);
	GMTP_CHECK_EQ_U(ip[9], 100);
	GMTP_CHECK_EQ_U(gmtp_wire_inet_csum(ip, v->ip_len), 0);
	for (i = 0; i < v->ip_len; i++)
		if (i < 9 || i > 11)
			GMTP_CHECK_EQ_U(ip[i], v->ip[i]);
	nvectors++;
}

static int argc_g;
static char **argv_g;

GMTP_TEST(test_golden_vectors)
{
	static struct vector v;
	int i;

	for (i = 1; i < argc_g; i++) {
		if (load(&v, argv_g[i]) != 0) {
			GMTP_FAIL_AT(argv_g[i], 0, "cannot load vector");
			continue;
		}
		check_vector(&v);
	}
}

/* Every packet type the 2026 QEMU captures contain must stay covered. */
GMTP_TEST(test_type_coverage)
{
	static const unsigned int required[] = {
		GMTP_WIRE_REQUEST, GMTP_WIRE_REQUESTNOTIFY, GMTP_WIRE_REGISTER,
		GMTP_WIRE_REGISTER_REPLY, GMTP_WIRE_ROUTE_NOTIFY, GMTP_WIRE_DATA,
		GMTP_WIRE_ACK, GMTP_WIRE_ELECT_REQUEST, GMTP_WIRE_ELECT_RESPONSE,
		GMTP_WIRE_CLOSE, GMTP_WIRE_RESET, GMTP_WIRE_FEEDBACK
	};
	size_t i;

	GMTP_CHECK(nvectors >= 12);
	for (i = 0; i < sizeof(required) / sizeof(required[0]); i++)
		if (!(types_seen & (1u << required[i])))
			GMTP_FAIL_AT(__FILE__, __LINE__, "no vector for %s",
				     gmtp_wire_type_name(required[i]));
}

int main(int argc, char **argv)
{
	argc_g = argc;
	argv_g = argv;
	if (argc < 2) {
		printf("usage: %s FILE.hex...\n", argv[0]);
		return 2;
	}
	GMTP_RUN(test_golden_vectors);
	GMTP_RUN(test_type_coverage);
	printf("# %d vectors\n", nvectors);
	return GMTP_TEST_SUMMARY();
}
