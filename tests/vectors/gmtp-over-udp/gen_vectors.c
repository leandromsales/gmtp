/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gen_vectors.c - GMTP-over-UDP golden vectors (docs/spec/gmtp-over-udp.md)
 *
 * Builds GMTP v1 packets with the REAL kernel uapi structs from
 * linux/patches/host-linux-net-next-latest/include/uapi/linux/gmtp.h,
 * assigning each field the way the kernel does (gmtp/common/net/gmtp/
 * output.c, gmtp-inter/build.c): ports and IPv4 addresses are already in
 * network byte order; sequence numbers, rates and timestamps are stored
 * in host byte order. The bytes are therefore the wire image that the
 * reference implementation emits on a little-endian GCC/clang target
 * (x86-64, AArch64), which Profile 1 of the spec freezes. The generator
 * refuses to run on a big-endian host.
 *
 * Vector classes (spec section 13):
 *   positive     two per packet type for the 17 implemented types, plus
 *                the GMTP-UDP control messages; expect accept
 *   conditional  the four types today's endpoints do not implement (2, 11,
 *                12, 13): expect accept, expect_if_unimplemented = P7
 *   legacy       "kernel-emitted legacy": version-0 packets built like the
 *                kernel senders that never set gh->version (spec 5.1, N9),
 *                with the gateway-normalized GMTP-UDP form (spec 9.2)
 *   boundary     size/count limits and IPv6/ADDR6/CHANNEL/UNICAST forms
 *   negative     one or more per MUST-discard rule and sub-condition of
 *                spec 4.4 / 5.4, each breaking one rule (discard + rule id)
 *   scenario     relay and reporter behaviour of spec 8.4 / 8.5: the state
 *                and the exact datagram that must result
 *
 * check_vectors.py re-derives the bytes from the spec tables alone and
 * runs the receive procedure of spec 4.4 on every vector.
 *
 * Build: see regen.sh.
 */
#include <arpa/inet.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <linux/gmtp.h> /* resolved to the uapi header by -I (regen.sh) */

_Static_assert(sizeof(struct gmtp_hdr) == 36, "gmtp_hdr must be 36 bytes");
_Static_assert(sizeof(struct gmtp_hdr_data) == 4, "data");
_Static_assert(sizeof(struct gmtp_hdr_ack) == 4, "ack");
_Static_assert(sizeof(struct gmtp_hdr_dataack) == 8, "dataack");
_Static_assert(sizeof(struct gmtp_hdr_feedback) == 8, "feedback");
_Static_assert(sizeof(struct gmtp_hdr_reset) == 4, "reset");
_Static_assert(sizeof(struct gmtp_hdr_register) == 16, "register");
_Static_assert(sizeof(struct gmtp_hdr_relay) == 20, "relay");
_Static_assert(sizeof(struct gmtp_hdr_register_reply) == 2, "register_reply");
_Static_assert(sizeof(struct gmtp_hdr_route) == 2, "route");
_Static_assert(sizeof(struct gmtp_hdr_reqnotify) == 36, "reqnotify");
_Static_assert(sizeof(struct gmtp_hdr_elect_request) == 17, "elect_request");
_Static_assert(sizeof(struct gmtp_hdr_elect_response) == 1, "elect_response");
_Static_assert(sizeof(struct gmtp_hdr_delegate) == 24, "delegate");

#define MAXPKT 4096

static const char *type_name[GMTP_NR_PKT_TYPES] = {
	"REQUEST", "REQUESTNOTIFY", "RESPONSE", "REGISTER", "REGISTER_REPLY",
	"ROUTE_NOTIFY", "RELAYQUERY", "RELAYQUERY_REPLY", "DATA", "ACK",
	"DATAACK", "MEDIADESC", "DATAPULL_REQUEST", "DATAPULL_RESPONSE",
	"ELECT_REQUEST", "ELECT_RESPONSE", "CLOSE", "RESET", "FEEDBACK",
	"DELEGATE", "DELEGATE_REPLY", "CC",
};

/* ---------- shim (spec section 4); all shim fields are network order ---------- */
#define SHIM_MAGIC0 0x0E
#define SHIM_MAGIC1 0x47
#define SHIM_VERSION 1
#define SHIM_F_K 0x08
#define SHIM_F_C 0x04
#define PROFILE_NONE 0x00
#define PROFILE_V1_LEGACY 0x01

#define OPT_PAD1 0x00
#define OPT_PADN 0x01
#define OPT_KEEPALIVE 0x02
#define OPT_PATH_TOKEN 0x03
#define OPT_TARGET 0x04
#define OPT_ADDR6 0x05
#define OPT_COOKIE 0x06
#define OPT_CHANNEL 0x07
#define OPT_UNICAST 0x08
#define OPT_ORIGIN 0x84

static uint16_t inet_csum(const uint8_t *p, size_t n)
{
	uint32_t s = 0;
	size_t i;
	for (i = 0; i + 1 < n; i += 2)
		s += (uint32_t)(p[i] << 8 | p[i + 1]);
	if (n & 1)
		s += (uint32_t)(p[n - 1] << 8);
	while (s >> 16)
		s = (s & 0xffff) + (s >> 16);
	s = ~s & 0xffff;
	return s == 0 ? 0xffff : (uint16_t)s;
}

/* (re)compute the Shim Checksum when C=1 */
static void recsum(uint8_t *u, size_t n)
{
	u[6] = u[7] = 0;
	if (u[2] & SHIM_F_C) {
		uint16_t c = inet_csum(u, n);
		u[6] = (uint8_t)(c >> 8);
		u[7] = (uint8_t)c;
	}
}

/* builds shim + opts + inner into out; returns total length */
static size_t encap(uint8_t *out, int flags, int profile, const uint8_t *opts,
		    size_t optlen, const uint8_t *inner, size_t innerlen)
{
	size_t shimlen = 8 + optlen;
	if (shimlen % 4 || shimlen > 1020) {
		fprintf(stderr, "bad options length %zu\n", optlen);
		exit(1);
	}
	out[0] = SHIM_MAGIC0;
	out[1] = SHIM_MAGIC1;
	out[2] = (uint8_t)(SHIM_VERSION << 4 | flags);
	out[3] = (uint8_t)(shimlen / 4);
	out[4] = (uint8_t)profile;
	out[5] = 0;
	memcpy(out + 8, opts, optlen);
	memcpy(out + shimlen, inner, innerlen);
	recsum(out, shimlen + innerlen);
	return shimlen + innerlen;
}

/* ---------- option writers; return bytes written ---------- */
static size_t o_pad_to4(uint8_t *o, size_t len)
{
	size_t n = 0;
	while ((len + n) % 4)
		o[n++] = OPT_PAD1;
	return n;
}
static size_t o_token(uint8_t *o)
{
	static const uint8_t tok[8] = {0xde, 0xad, 0xbe, 0xef, 0x01, 0x23, 0x45, 0x67};
	o[0] = OPT_PATH_TOKEN; o[1] = 10; memcpy(o + 2, tok, 8);
	return 10;
}
static size_t o_target4(uint8_t *o, const char *ip, uint16_t port)
{
	struct in_addr a;
	inet_pton(AF_INET, ip, &a);
	o[0] = OPT_TARGET; o[1] = 10; o[2] = 4; o[3] = 0;
	o[4] = (uint8_t)(port >> 8); o[5] = (uint8_t)port;
	memcpy(o + 6, &a, 4);
	return 10;
}
static size_t o_target6(uint8_t *o, const char *ip, uint16_t port)
{
	o[0] = OPT_TARGET; o[1] = 22; o[2] = 6; o[3] = 0;
	o[4] = (uint8_t)(port >> 8); o[5] = (uint8_t)port;
	inet_pton(AF_INET6, ip, o + 6);
	return 22;
}
static size_t o_origin4(uint8_t *o, const char *ip, uint8_t proto)
{
	struct in_addr a;
	inet_pton(AF_INET, ip, &a);
	o[0] = OPT_ORIGIN; o[1] = 8; o[2] = 4; o[3] = proto;
	memcpy(o + 4, &a, 4);
	return 8;
}
static size_t o_origin6(uint8_t *o, const char *ip, uint8_t proto)
{
	o[0] = OPT_ORIGIN; o[1] = 20; o[2] = 6; o[3] = proto;
	inet_pton(AF_INET6, ip, o + 4);
	return 20;
}
static size_t o_addr6(uint8_t *o, uint8_t field, uint8_t index, const char *ip)
{
	o[0] = OPT_ADDR6; o[1] = 20; o[2] = field; o[3] = index;
	inet_pton(AF_INET6, ip, o + 4);
	return 20;
}
static size_t o_keepalive(uint8_t *o, uint8_t kind, uint32_t nonce, uint16_t size)
{
	o[0] = OPT_KEEPALIVE; o[1] = 10; o[2] = kind; o[3] = 0;
	o[4] = (uint8_t)(nonce >> 24); o[5] = (uint8_t)(nonce >> 16);
	o[6] = (uint8_t)(nonce >> 8); o[7] = (uint8_t)nonce;
	o[8] = (uint8_t)(size >> 8); o[9] = (uint8_t)size;
	return 10;
}
static size_t o_cookie(uint8_t *o)
{
	static const uint8_t c[8] = {0x8b, 0xad, 0xf0, 0x0d, 0x5e, 0xed, 0x00, 0x01};
	o[0] = OPT_COOKIE; o[1] = 10; memcpy(o + 2, c, 8);
	return 10;
}
static size_t o_channel(uint8_t *o, uint16_t handle)
{
	o[0] = OPT_CHANNEL; o[1] = 4; o[2] = (uint8_t)(handle >> 8); o[3] = (uint8_t)handle;
	return 4;
}
static size_t o_unicast(uint8_t *o)
{
	o[0] = OPT_UNICAST; o[1] = 2;
	return 2;
}

/* ---------- JSON helpers ---------- */
static int first_vec = 1;
static int n_class[8];
static void hex(const uint8_t *p, size_t n)
{
	size_t i;
	putchar('"');
	for (i = 0; i < n; i++)
		printf("%02x", p[i]);
	putchar('"');
}

struct fields {
	int version, type, hdrlen, server_rtt, pull, relay;
	unsigned sport, dport;
	uint32_t seq, transm_r;
	uint8_t flowname[16];
	char var[8192]; /* JSON object text for the variable part */
	size_t payload_len, ext_len;
};

enum vclass { C_POSITIVE, C_CONDITIONAL, C_LEGACY, C_BOUNDARY, C_NEGATIVE, C_SCENARIO };
static const char *class_name[] = {"positive", "conditional", "legacy", "boundary", "negative",
				   "scenario"};

/*
 * rule != NULL: expect discard with that rule id. For a conditional vector
 * (a well-formed packet of a type that some endpoints do not implement) the
 * rule is the one that fires on an endpoint that does not implement it, and
 * the plain expectation is accept.
 */
static void head(const char *name, enum vclass cl, const char *desc, const char *rule)
{
	int cond = cl == C_CONDITIONAL;
	printf("%s\n    {\"name\": \"%s\", \"class\": \"%s\", \"description\": \"%s\", "
	       "\"expect\": \"%s\"",
	       first_vec ? "" : ",", name, class_name[cl], desc,
	       (rule && !cond) ? "discard" : "accept");
	if (rule && !cond)
		printf(", \"rule\": \"%s\"", rule);
	if (rule && cond)
		printf(", \"expect_if_unimplemented\": {\"result\": \"discard\", \"rule\": \"%s\"}",
		       rule);
	first_vec = 0;
	n_class[cl]++;
}

static void fields_json(const struct fields *f)
{
	int i;
	printf(",\n     \"gmtp\": {\"version\": %d, \"type\": %d, \"type_name\": \"%s\", "
	       "\"hdrlen\": %d, \"server_rtt\": %d, \"pull\": %d, \"relay\": %d, "
	       "\"sport\": %u, \"dport\": %u, \"seq\": %u, \"transm_r\": %u, \"flowname\": \"",
	       f->version, f->type, type_name[f->type], f->hdrlen, f->server_rtt, f->pull,
	       f->relay, f->sport, f->dport, f->seq, f->transm_r);
	for (i = 0; i < 16; i++)
		printf("%02x", f->flowname[i]);
	printf("\", \"variable\": %s, \"header_extension_len\": %zu, \"payload_len\": %zu}",
	       f->var, f->ext_len, f->payload_len);
}

/* a vector whose inner packet has decoded fields */
static void emit(const char *name, enum vclass cl, const char *desc, const char *rule,
		 const struct fields *f, const uint8_t *gmtp, size_t glen, const uint8_t *opts,
		 size_t optlen, const char *optdesc)
{
	uint8_t udp[MAXPKT + 1100];
	size_t ulen = encap(udp, SHIM_F_C, PROFILE_V1_LEGACY, opts, optlen, gmtp, glen);
	head(name, cl, desc, rule);
	fields_json(f);
	printf(",\n     \"native_ip_payload_hex\": ");
	hex(gmtp, glen);
	printf(",\n     \"shim\": {\"flags\": \"C\", \"profile\": 1, \"shim_len_words\": %zu, "
	       "\"options\": \"%s\"},\n     \"udp_payload_hex\": ", (8 + optlen) / 4, optdesc);
	hex(udp, ulen);
	printf("}");
}

/* a vector given directly as UDP payload bytes (control or negative) */
static void emit_raw(const char *name, enum vclass cl, const char *desc, const char *rule,
		     const uint8_t *udp, size_t ulen)
{
	head(name, cl, desc, rule);
	printf(",\n     \"udp_payload_hex\": ");
	hex(udp, ulen);
	printf("}");
}

/* ---------- GMTP builder: mirrors gmtp_transmit_skb() field assignment ---------- */
static size_t build(uint8_t *buf, struct fields *f, const void *var, size_t varlen,
		    const uint8_t *payload, size_t plen)
{
	struct gmtp_hdr *gh = (struct gmtp_hdr *)buf;
	size_t hl = sizeof(*gh) + varlen + f->ext_len;
	memset(buf, 0, hl + plen);
	gh->version = (uint8_t)f->version;   /* 0 for the legacy senders (N9) */
	gh->type = (uint8_t)f->type;
	gh->hdrlen = (uint16_t)hl;
	gh->server_rtt = (uint16_t)f->server_rtt;
	gh->pull = (uint8_t)f->pull;
	gh->relay = (uint8_t)f->relay;
	gh->sport = htons((uint16_t)f->sport);   /* inet->inet_sport is __be16 */
	gh->dport = htons((uint16_t)f->dport);
	gh->seq = f->seq;                        /* host order, as in output.c */
	gh->transm_r = f->transm_r;              /* host order, as in output.c */
	memcpy(gh->flowname, f->flowname, 16);
	memcpy(buf + sizeof(*gh), var, varlen);
	memcpy(buf + hl, payload, plen);
	f->hdrlen = (int)hl;
	f->payload_len = plen;
	return hl + plen;
}

static void fill(uint8_t *p, size_t n, uint8_t seed)
{
	size_t i;
	for (i = 0; i < n; i++)
		p[i] = (uint8_t)(seed + i * 7);
}

static uint32_t ip4(const char *s)
{
	struct in_addr a;
	if (inet_pton(AF_INET, s, &a) != 1)
		exit(2);
	return a.s_addr; /* network order */
}

static void base(struct fields *f, int type, int variant)
{
	memset(f, 0, sizeof(*f));
	f->version = GMTP_VERSION;
	f->type = type;
	if (variant == 0) {
		f->server_rtt = 64; f->pull = 0; f->relay = 0;
		f->sport = 49200; f->dport = 2000;
		f->seq = 0x00000001u + (uint32_t)type; f->transm_r = 125000;
		fill(f->flowname, 16, 0x10);
	} else {
		f->server_rtt = 4095; f->pull = 1; f->relay = 1;
		f->sport = 2000; f->dport = 61234;
		f->seq = 0xA1B2C3D4u ^ (uint32_t)type; f->transm_r = 0x01020304u;
		fill(f->flowname, 16, 0xF0);
	}
	strcpy(f->var, "{}");
}

static void relay_entry(struct gmtp_hdr_relay *r, uint8_t seed, uint32_t ip_be)
{
	fill(r->relay_id, 16, seed);
	r->relay_ip = ip_be;
}

/* REGISTER_REPLY / ROUTE_NOTIFY with n relays 10.0.(i/250).(i%250+1); ips[i]==0 => 0.0.0.0 */
static size_t relay_list_var(uint8_t *var, struct fields *f, int ucc, int n, const uint32_t *zero_mask)
{
	struct gmtp_hdr_register_reply *r = (void *)var;
	struct gmtp_hdr_relay *list = (struct gmtp_hdr_relay *)(var + sizeof(*r));
	char *p;
	int i;
	r->ucc_type = (uint8_t)ucc;
	r->nrelays = (uint8_t)n;
	p = f->var + sprintf(f->var, "{\"ucc_type\": %d, \"nrelays\": %d, \"relays\": [", ucc, n);
	for (i = 0; i < n; i++) {
		char ip[32];
		int z = zero_mask && zero_mask[i];
		if (z)
			strcpy(ip, "0.0.0.0");
		else
			sprintf(ip, "10.0.%d.%d", i / 250, i % 250 + 1);
		relay_entry(&list[i], (uint8_t)(0x50 + i), ip4(ip));
		p += sprintf(p, "%s{\"relay_id_seed\": %d, \"relay_ip\": \"%s\"}", i ? ", " : "",
			     (0x50 + i) & 0xFF, ip);
	}
	sprintf(p, "]}");
	return sizeof(*r) + (size_t)n * sizeof(struct gmtp_hdr_relay);
}

/* ---------------------------------------------------------------------- */
/* positive vectors: two per type                                           */
/* ---------------------------------------------------------------------- */
static void positives(void)
{
	uint8_t pkt[MAXPKT], var[2048], payload[256], opts[64];
	struct fields f;
	int type, v;
	char name[64], desc[256];

	/* Types 0..20 only: type 21 (GMTP_PKT_CC) is native-only (P3). */
	for (type = 0; type <= 20; type++) {
		for (v = 0; v < 2; v++) {
			size_t varlen = 0, plen = 0, glen, optlen = 0;
			char optdesc[160] = "";
			const char *rule = NULL;
			base(&f, type, v);
			memset(var, 0, sizeof(var));
			switch (type) {
			case GMTP_PKT_REQUESTNOTIFY: {
				/* GMTP-UDP: reporter_addr 0.0.0.0, reporter_port = relay handle (8.5) */
				struct gmtp_hdr_reqnotify *r = (void *)var;
				if (!v) { f.sport = 2000; f.dport = 49200; } /* relay -> client: swapped REQUEST ports */
				r->rn_code = v ? GMTP_REQNOTIFY_CODE_WAIT : GMTP_REQNOTIFY_CODE_OK;
				r->mcst_addr = v ? 0 : ip4("239.192.0.1");
				r->mcst_port = v ? 0 : htons(2000);
				fill(r->relay_id, 16, (uint8_t)(0x30 + v));
				r->reporter_addr = 0;
				r->reporter_port = htons(v ? 0 : 49300);
				r->max_nclients = 0; /* a reporter is announced: the client is not one itself */
				varlen = sizeof(*r);
				snprintf(f.var, sizeof(f.var),
					 "{\"rn_code\": %d, \"mcst_addr\": \"%s\", \"mcst_port\": %d, "
					 "\"relay_id_seed\": %d, \"reporter_addr\": \"0.0.0.0\", "
					 "\"reporter_port\": %d, \"max_nclients\": %d}",
					 v ? 1 : 0, v ? "0.0.0.0" : "239.192.0.1", v ? 0 : 2000,
					 0x30 + v, v ? 0 : 49300, 0);
				break;
			}
			case GMTP_PKT_REGISTER: {
				struct gmtp_hdr_register *r = (void *)var;
				fill(r->relay_id, 16, (uint8_t)(0x40 + v));
				varlen = sizeof(*r);
				snprintf(f.var, sizeof(f.var), "{\"relay_id_seed\": %d}", 0x40 + v);
				break;
			}
			case GMTP_PKT_REGISTER_REPLY:
			case GMTP_PKT_ROUTE_NOTIFY: {
				int n = type == GMTP_PKT_REGISTER_REPLY ? (v ? 2 : 0) : (v ? 3 : 1);
				varlen = relay_list_var(var, &f, v ? 1 : 0, n, NULL);
				break;
			}
			case GMTP_PKT_RELAYQUERY_REPLY: {
				/* UDP profile: payload carries one gmtp_hdr_relay (spec 8.2.2) */
				struct gmtp_hdr_relay r;
				relay_entry(&r, (uint8_t)(0x60 + v), ip4(v ? "0.0.0.0" : "10.0.0.1"));
				memcpy(payload, &r, sizeof(r));
				plen = sizeof(r);
				snprintf(f.var, sizeof(f.var),
					 "{\"payload_relay\": {\"relay_id_seed\": %d, \"relay_ip\": \"%s\"}}",
					 0x60 + v, v ? "0.0.0.0" : "10.0.0.1");
				if (v) {
					optlen = o_addr6(opts, 5, 0, "2001:db8::1");
					strcpy(optdesc, "ADDR6(field=5,index=0,2001:db8::1)");
				}
				break;
			}
			case GMTP_PKT_DATA: {
				struct gmtp_hdr_data *d = (void *)var;
				d->tstamp = v ? 0xFFFFFFF0u : 1000u; /* host order (jiffies_to_msecs) */
				varlen = sizeof(*d);
				plen = v ? 188 : 16; /* v1: one MPEG-TS packet */
				fill(payload, plen, (uint8_t)(0x47 + v));
				if (v) payload[0] = 0x47;
				snprintf(f.var, sizeof(f.var), "{\"tstamp\": %u, \"payload_seed\": %d}",
					 v ? 0xFFFFFFF0u : 1000u, 0x47 + v);
				break;
			}
			case GMTP_PKT_ACK: {
				struct gmtp_hdr_ack *a = (void *)var;
				a->orig_tstamp = v ? 0x00ABCDEFu : 1000u;
				varlen = sizeof(*a);
				snprintf(f.var, sizeof(f.var), "{\"orig_tstamp\": %u}", v ? 0x00ABCDEFu : 1000u);
				break;
			}
			case GMTP_PKT_DATAACK: {
				struct gmtp_hdr_dataack *d = (void *)var;
				d->data_hdr.tstamp = v ? 7777777u : 2000u;
				d->ack_hdr.orig_tstamp = v ? 7777000u : 1990u;
				varlen = sizeof(*d);
				plen = v ? 32 : 8;
				fill(payload, plen, (uint8_t)(0x90 + v));
				snprintf(f.var, sizeof(f.var),
					 "{\"tstamp\": %u, \"orig_tstamp\": %u, \"payload_seed\": %d}",
					 v ? 7777777u : 2000u, v ? 7777000u : 1990u, 0x90 + v);
				break;
			}
			case GMTP_PKT_ELECT_REQUEST: {
				struct gmtp_hdr_elect_request *e = (void *)var;
				fill(e->relay_id, 16, (uint8_t)(0x70 + v));
				e->max_nclients = v ? 255 : 5;
				varlen = sizeof(*e);
				snprintf(f.var, sizeof(f.var), "{\"relay_id_seed\": %d, \"max_nclients\": %d}",
					 0x70 + v, v ? 255 : 5);
				if (v) { /* relay -> reporter hop of the reporter channel (8.5) */
					f.sport = 52113; /* client handle H_c, picked by the relay */
					optlen = o_channel(opts, (uint16_t)f.sport);
					optlen += o_pad_to4(opts + optlen, optlen);
					snprintf(optdesc, sizeof(optdesc), "CHANNEL(handle=%u)", f.sport);
				}
				break;
			}
			case GMTP_PKT_ELECT_RESPONSE: {
				struct gmtp_hdr_elect_response *e = (void *)var;
				e->elect_code = v ? GMTP_ELECT_AUTO : GMTP_ELECT_ACCEPT;
				varlen = sizeof(*e);
				snprintf(f.var, sizeof(f.var), "{\"elect_code\": %d}", v ? 2 : 0);
				break;
			}
			case GMTP_PKT_RESET: {
				struct gmtp_hdr_reset *r = (void *)var;
				r->reset_code = v ? GMTP_RESET_CODE_PACKET_ERROR : GMTP_RESET_CODE_CLOSED;
				if (v) r->reset_data[0] = GMTP_PKT_DATA; /* output.c: data[0] = rx type */
				varlen = sizeof(*r);
				snprintf(f.var, sizeof(f.var), "{\"reset_code\": %d, \"reset_data\": [%d, 0, 0]}",
					 v ? 4 : 1, v ? 8 : 0);
				break;
			}
			case GMTP_PKT_FEEDBACK: {
				struct gmtp_hdr_feedback *fb = (void *)var;
				fb->orig_tstamp = v ? 0x12345678u : 3000u;
				fb->nclients = v ? 200 : 3;
				varlen = sizeof(*fb);
				snprintf(f.var, sizeof(f.var), "{\"orig_tstamp\": %u, \"nclients\": %d}",
					 v ? 0x12345678u : 3000u, v ? 200 : 3);
				break;
			}
			case GMTP_PKT_DELEGATE:
			case GMTP_PKT_DELEGATE_REPLY: {
				struct gmtp_hdr_delegate *d = (void *)var;
				relay_entry(&d->relay, (uint8_t)(0x80 + v), ip4(v ? "203.0.113.9" : "10.0.0.1"));
				d->relay_port = htons(v ? 65535 : 2000);
				varlen = sizeof(*d);
				snprintf(f.var, sizeof(f.var),
					 "{\"relay_id_seed\": %d, \"relay_ip\": \"%s\", \"relay_port\": %d}",
					 0x80 + v, v ? "203.0.113.9" : "10.0.0.1", v ? 65535 : 2000);
				break;
			}
			case GMTP_PKT_RESPONSE:
			case GMTP_PKT_MEDIADESC:
			case GMTP_PKT_DATAPULL_REQUEST:
			case GMTP_PKT_DATAPULL_RESPONSE:
				rule = "P7"; /* conditional: P7 only on endpoints that do not implement the type */
				break;
			default:
				break; /* header-only types */
			}
			glen = build(pkt, &f, var, varlen, payload, plen);
			if (v && optlen == 0 && (type == GMTP_PKT_REQUEST || type == GMTP_PKT_REGISTER)) {
				/* initiator upstream packet with PATH_TOKEN + TARGET (IPv4) */
				optlen = o_token(opts);
				optlen += o_target4(opts + optlen, "192.0.2.1", 61230);
				strcpy(optdesc, "PATH_TOKEN(deadbeef01234567) TARGET(192.0.2.1 udp/61230)");
			}
			if (v && optlen == 0 && type == GMTP_PKT_DATA) {
				/* gateway output: ORIGIN(IPv4, proto 100, 10.0.0.2) */
				optlen = o_origin4(opts, "10.0.0.2", 100);
				strcpy(optdesc, "ORIGIN(ipv4, proto 100, 10.0.0.2)");
			}
			snprintf(name, sizeof(name), "%s-%c", type_name[type], v ? 'b' : 'a');
			snprintf(desc, sizeof(desc), "%s, variant %c (%s)%s", type_name[type],
				 v ? 'b' : 'a', v ? "edge values, options where they apply" : "typical values, no options",
				 rule ? "; well-formed; endpoints that do not implement the type discard it (rule P7)" : "");
			emit(name, rule ? C_CONDITIONAL : C_POSITIVE, desc, rule, &f, pkt, glen, opts, optlen, optdesc);
		}
	}
}

/* ---------------------------------------------------------------------- */
/* kernel-emitted legacy (version 0) vectors, spec 5.1 and N9              */
/* ---------------------------------------------------------------------- */
static void legacy_one(const char *name, const char *desc, struct fields *f,
		       const uint8_t *var, size_t varlen)
{
	uint8_t pkt[MAXPKT], norm[MAXPKT], opts[32], udp[MAXPKT + 64];
	size_t glen, optlen, ulen;
	f->version = 0;
	glen = build(pkt, f, var, varlen, NULL, 0);
	head(name, C_LEGACY, desc, NULL);
	fields_json(f);
	printf(",\n     \"native_ip_payload_hex\": ");
	hex(pkt, glen);
	ulen = encap(udp, SHIM_F_C, PROFILE_V1_LEGACY, NULL, 0, pkt, glen);
	printf(",\n     \"shim\": {\"flags\": \"C\", \"profile\": 1, \"shim_len_words\": 2, \"options\": \"\"},"
	       "\n     \"udp_payload_hex\": ");
	hex(udp, ulen);
	/* gateway output (9.2): version normalized to 1, ORIGIN added */
	memcpy(norm, pkt, glen);
	norm[0] = (uint8_t)((norm[0] & ~0x03) | GMTP_VERSION);
	optlen = o_origin4(opts, "10.0.0.2", 100);
	ulen = encap(udp, SHIM_F_C, PROFILE_V1_LEGACY, opts, optlen, norm, glen);
	printf(",\n     \"gateway_udp_payload_hex\": ");
	hex(udp, ulen);
	printf("}");
}

static void legacies(void)
{
	uint8_t var[256];
	struct fields f;

	/* gmtp_make_register_reply() (output.c): server reply, server_rtt = GMTP_DEFAULT_RTT */
	base(&f, GMTP_PKT_REGISTER_REPLY, 0);
	f.sport = 2000; f.dport = 49200; f.seq = 0x5EED0001u;
	memset(var, 0, sizeof(var));
	legacy_one("LEGACY-REGISTER_REPLY-server",
		   "kernel-emitted legacy: gmtp_make_register_reply() sends version 0",
		   &f, var, relay_list_var(var, &f, 0, 0, NULL));

	/* same reply after one relay ran gmtp_add_relayid() in transit (version still 0) */
	base(&f, GMTP_PKT_REGISTER_REPLY, 0);
	f.sport = 2000; f.dport = 49200; f.seq = 0x5EED0001u;
	memset(var, 0, sizeof(var));
	legacy_one("LEGACY-REGISTER_REPLY-relayed",
		   "kernel-emitted legacy: version-0 REGISTER_REPLY after gmtp_add_relayid() appended one entry",
		   &f, var, relay_list_var(var, &f, 0, 1, NULL));

	/* gmtp_make_register_reply_open() (output.c:276-300): reply to a REGISTER received on an
	 * OPEN socket; ports swapped, seq, server_rtt and transm_r copied from the REGISTER,
	 * ucc_type = tx_ucc_type, no relay entries; version never set (input.c:676-679) */
	base(&f, GMTP_PKT_REGISTER_REPLY, 0);
	f.sport = 2000; f.dport = 49200; f.seq = 0x5EED0002u; f.server_rtt = 100; f.transm_r = 250000;
	memset(var, 0, sizeof(var));
	legacy_one("LEGACY-REGISTER_REPLY-open",
		   "kernel-emitted legacy: gmtp_make_register_reply_open() sends version 0 (ucc_type 1, copied rtt and rate)",
		   &f, var, relay_list_var(var, &f, 1, 0, NULL));

	/* gmtp_ctl_make_reset(): answer to an offending DATA */
	base(&f, GMTP_PKT_RESET, 0);
	memset(var, 0, sizeof(var));
	var[0] = GMTP_RESET_CODE_PACKET_ERROR; var[1] = GMTP_PKT_DATA;
	snprintf(f.var, sizeof(f.var), "{\"reset_code\": 4, \"reset_data\": [8, 0, 0]}");
	legacy_one("LEGACY-RESET-ctl", "kernel-emitted legacy: gmtp_ctl_make_reset() sends version 0",
		   &f, var, 4);

	/* gmtp_ctl_make_ack(): ACK of a DATA, orig_tstamp copied */
	base(&f, GMTP_PKT_ACK, 0);
	memset(var, 0, sizeof(var));
	{ uint32_t t = 1000u; memcpy(var, &t, 4); }
	snprintf(f.var, sizeof(f.var), "{\"orig_tstamp\": 1000}");
	legacy_one("LEGACY-ACK-ctl", "kernel-emitted legacy: gmtp_ctl_make_ack() sends version 0",
		   &f, var, 4);

	/* gmtp_ctl_make_elect_response() */
	base(&f, GMTP_PKT_ELECT_RESPONSE, 0);
	memset(var, 0, sizeof(var));
	var[0] = GMTP_ELECT_ACCEPT;
	snprintf(f.var, sizeof(f.var), "{\"elect_code\": 0}");
	legacy_one("LEGACY-ELECT_RESPONSE-ctl",
		   "kernel-emitted legacy: gmtp_ctl_make_elect_response() sends version 0", &f, var, 1);

	/* gmtp_make_delegate(): server_rtt assigned without TO_U12 */
	base(&f, GMTP_PKT_DELEGATE, 0);
	memset(var, 0, sizeof(var));
	{
		struct gmtp_hdr_delegate *d = (void *)var;
		relay_entry(&d->relay, 0x80, ip4("10.0.0.1"));
		d->relay_port = htons(2000);
	}
	snprintf(f.var, sizeof(f.var),
		 "{\"relay_id_seed\": 128, \"relay_ip\": \"10.0.0.1\", \"relay_port\": 2000}");
	legacy_one("LEGACY-DELEGATE", "kernel-emitted legacy: gmtp_make_delegate() sends version 0",
		   &f, var, 24);
}

/* ---------------------------------------------------------------------- */
/* boundary vectors                                                        */
/* ---------------------------------------------------------------------- */
static void boundaries(void)
{
	static uint8_t pkt[MAXPKT], var[MAXPKT], payload[64], opts[1100];
	struct fields f;
	size_t glen, optlen, i;

	/* B: 57 relays, the most that fit the 1200-octet base PLPMTU */
	base(&f, GMTP_PKT_REGISTER_REPLY, 0);
	glen = build(pkt, &f, var, relay_list_var(var, &f, 0, 57, NULL), NULL, 0);
	emit("BOUNDARY-REGISTER_REPLY-57", C_BOUNDARY,
	     "57 relay entries: UDP payload 1186, the most that fit BASE_PLPMTU 1200", NULL,
	     &f, pkt, glen, NULL, 0, "");

	/* B: 69 relays, GMTP_MAX_RELAY_NUM */
	base(&f, GMTP_PKT_ROUTE_NOTIFY, 1);
	glen = build(pkt, &f, var, relay_list_var(var, &f, 1, 69, NULL), NULL, 0);
	emit("BOUNDARY-ROUTE_NOTIFY-69", C_BOUNDARY,
	     "69 relay entries (GMTP_MAX_RELAY_NUM): UDP payload 1426, needs PLPMTU >= 1426", NULL,
	     &f, pkt, glen, NULL, 0, "");

	/* B: hdrlen 2047 with a 2011-octet header extension */
	base(&f, GMTP_PKT_REQUEST, 0);
	f.ext_len = 2047 - 36;
	glen = build(pkt, &f, NULL, 0, NULL, 0);
	emit("BOUNDARY-REQUEST-hdrlen2047", C_BOUNDARY,
	     "hdrlen 2047 (maximum) with 2011 octets of ignored header extension; UDP payload 2055, above BASE_PLPMTU",
	     NULL, &f, pkt, glen, NULL, 0, "");

	/* B: Shim Len 255 (1020-octet shim) on a CLOSE */
	base(&f, GMTP_PKT_CLOSE, 0);
	glen = build(pkt, &f, NULL, 0, NULL, 0);
	optlen = 0;
	for (i = 0; i < 3; i++) { opts[optlen] = OPT_PADN; opts[optlen + 1] = 255; memset(opts + optlen + 2, 0, 253); optlen += 255; }
	opts[optlen] = OPT_PADN; opts[optlen + 1] = 247; memset(opts + optlen + 2, 0, 245); optlen += 247;
	emit("BOUNDARY-CLOSE-shimlen255", C_BOUNDARY, "Shim Len 255 (1020-octet shim of PADN options)",
	     NULL, &f, pkt, glen, opts, optlen, "PADN(255) x3 PADN(247)");

	/* B: REQUEST with IPv6 TARGET, PATH_TOKEN and UNICAST */
	base(&f, GMTP_PKT_REQUEST, 1);
	glen = build(pkt, &f, NULL, 0, NULL, 0);
	optlen = o_token(opts);
	optlen += o_target6(opts + optlen, "2001:db8::10", 61230);
	optlen += o_unicast(opts + optlen);
	optlen += o_pad_to4(opts + optlen, optlen);
	emit("BOUNDARY-REQUEST-target6-unicast", C_BOUNDARY,
	     "REQUEST to a relay with IPv6 TARGET (Length 22), PATH_TOKEN and UNICAST", NULL, &f, pkt,
	     glen, opts, optlen, "PATH_TOKEN TARGET(2001:db8::10 udp/61230) UNICAST");

	/* B: DATA with IPv6 ORIGIN and an odd payload length (Shim Checksum odd padding) */
	base(&f, GMTP_PKT_DATA, 0);
	{
		struct gmtp_hdr_data d = {.tstamp = 4242u};
		fill(payload, 17, 0x33);
		snprintf(f.var, sizeof(f.var), "{\"tstamp\": 4242, \"payload_seed\": 51}");
		glen = build(pkt, &f, &d, sizeof(d), payload, 17);
	}
	optlen = o_origin6(opts, "2001:db8::2", 17);
	emit("BOUNDARY-DATA-origin6-odd", C_BOUNDARY,
	     "DATA with IPv6 ORIGIN (Length 20) and a 17-octet payload (odd checksum length)", NULL,
	     &f, pkt, glen, opts, optlen, "ORIGIN(ipv6, proto 17, 2001:db8::2)");

	/* B: DELEGATE with ADDR6 field 1 */
	base(&f, GMTP_PKT_DELEGATE, 1);
	memset(var, 0, 64);
	{
		struct gmtp_hdr_delegate *d = (void *)var;
		relay_entry(&d->relay, 0x81, 0);
		d->relay_port = htons(2000);
	}
	snprintf(f.var, sizeof(f.var),
		 "{\"relay_id_seed\": 129, \"relay_ip\": \"0.0.0.0\", \"relay_port\": 2000}");
	glen = build(pkt, &f, var, 24, NULL, 0);
	optlen = o_addr6(opts, 1, 0, "2001:db8::9");
	emit("BOUNDARY-DELEGATE-addr6", C_BOUNDARY, "DELEGATE naming an IPv6 relay: ADDR6 field id 1",
	     NULL, &f, pkt, glen, opts, optlen, "ADDR6(field=1,index=0,2001:db8::9)");

	/* B: REQUESTNOTIFY with an IPv6 transient multicast channel: ADDR6 field 2 */
	base(&f, GMTP_PKT_REQUESTNOTIFY, 0);
	memset(var, 0, 64);
	{
		struct gmtp_hdr_reqnotify *r = (void *)var;
		r->rn_code = GMTP_REQNOTIFY_CODE_OK;
		r->mcst_addr = 0;
		r->mcst_port = htons(50000);
		fill(r->relay_id, 16, 0x31);
		r->reporter_addr = 0;
		r->reporter_port = htons(49301);
		r->max_nclients = 0;
	}
	snprintf(f.var, sizeof(f.var),
		 "{\"rn_code\": 0, \"mcst_addr\": \"0.0.0.0\", \"mcst_port\": 50000, \"relay_id_seed\": 49, "
		 "\"reporter_addr\": \"0.0.0.0\", \"reporter_port\": 49301, \"max_nclients\": 0}");
	glen = build(pkt, &f, var, 36, NULL, 0);
	optlen = o_addr6(opts, 2, 0, "ff18::4d:1");
	emit("BOUNDARY-REQUESTNOTIFY-addr6-mcast", C_BOUNDARY,
	     "REQUESTNOTIFY with an IPv6 organization-local transient channel ff18::4d:1 (ADDR6 field id 2)",
	     NULL, &f, pkt, glen, opts, optlen, "ADDR6(field=2,index=0,ff18::4d:1)");

	/* B: REGISTER_REPLY, 2 relays, second one IPv6: ADDR6 field 4 index 1 */
	base(&f, GMTP_PKT_REGISTER_REPLY, 0);
	{
		uint32_t zm[2] = {0, 1};
		glen = build(pkt, &f, var, relay_list_var(var, &f, 0, 2, zm), NULL, 0);
	}
	optlen = o_addr6(opts, 4, 1, "2001:db8::51");
	emit("BOUNDARY-REGISTER_REPLY-addr6", C_BOUNDARY,
	     "relay list whose entry 1 is IPv6: ADDR6 field id 4, index 1", NULL, &f, pkt, glen, opts,
	     optlen, "ADDR6(field=4,index=1,2001:db8::51)");

	/* B: ROUTE_NOTIFY with 50 IPv6 relays: 50 ADDR6 options (shim 1008 octets) */
	base(&f, GMTP_PKT_ROUTE_NOTIFY, 0);
	{
		static uint32_t zm[50];
		char a6[48];
		for (i = 0; i < 50; i++) zm[i] = 1;
		glen = build(pkt, &f, var, relay_list_var(var, &f, 0, 50, zm), NULL, 0);
		optlen = 0;
		for (i = 0; i < 50; i++) {
			snprintf(a6, sizeof(a6), "2001:db8::%zx", 0x100 + i);
			optlen += o_addr6(opts + optlen, 4, (uint8_t)i, a6);
		}
	}
	emit("BOUNDARY-ROUTE_NOTIFY-50xADDR6", C_BOUNDARY,
	     "50 IPv6 relay entries, the most ADDR6 options a 1020-octet shim holds; UDP payload 2046, above a 1500-octet path",
	     NULL, &f, pkt, glen, opts, optlen, "ADDR6(field=4,index=0..49)");

	/* B: ACK on the reporter channel, client -> relay hop: CHANNEL = dport (reporter handle) */
	base(&f, GMTP_PKT_ACK, 0);
	f.dport = 49300;
	{
		struct gmtp_hdr_ack a = {.orig_tstamp = 1000u};
		snprintf(f.var, sizeof(f.var), "{\"orig_tstamp\": 1000}");
		glen = build(pkt, &f, &a, sizeof(a), NULL, 0);
	}
	optlen = o_channel(opts, 49300);
	optlen += o_pad_to4(opts + optlen, optlen);
	emit("BOUNDARY-ACK-channel", C_BOUNDARY,
	     "client ACK to its reporter through the relay (reporter channel, CHANNEL = reporter handle 49300)",
	     NULL, &f, pkt, glen, opts, optlen, "CHANNEL(handle=49300)");
}

/* ---------------------------------------------------------------------- */
/* control messages (K=1)                                                  */
/* ---------------------------------------------------------------------- */
static void controls(void)
{
	uint8_t o[64], udp[1400], body[1200];
	size_t n, ulen;

	n = o_keepalive(o, 0, 0x11223344u, 0);
	n += o_pad_to4(o + n, n);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, n, NULL, 0);
	emit_raw("KEEPALIVE-a", C_POSITIVE, "NAT keepalive (kind 0), nonce 0x11223344", NULL, udp, ulen);

	n = o_keepalive(o, 0, 0xCAFEBABEu, 0);
	n += o_token(o + n);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, n, NULL, 0);
	emit_raw("KEEPALIVE-b", C_POSITIVE, "NAT keepalive with PATH_TOKEN", NULL, udp, ulen);

	/* DPLPMTUD probe: 20-octet shim + zero probe body = 1200-octet UDP payload */
	memset(body, 0, sizeof(body));
	n = o_keepalive(o, 1, 0x000004B0u, 1200);
	n += o_pad_to4(o + n, n);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, n, body, 1200 - 8 - n);
	emit_raw("PROBE-a", C_POSITIVE, "DPLPMTUD probe (kind 1), probed size 1200 = total UDP payload",
		 NULL, udp, ulen);

	n = o_keepalive(o, 2, 0x000004B0u, 1200);
	n += o_pad_to4(o + n, n);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, n, NULL, 0);
	emit_raw("PROBE_ACK-a", C_POSITIVE, "probe-ack (kind 2) echoing nonce and size 1200", NULL, udp, ulen);

	/* path-validation probe carrying a COOKIE, and its ack echoing it (7.3, 7.4) */
	n = o_keepalive(o, 1, 0x0BADCAFEu, 0);
	n += o_cookie(o + n);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, n, NULL, 0);
	emit_raw("PROBE-b", C_POSITIVE, "path-validation probe (kind 1, Size 0, no body) with COOKIE",
		 NULL, udp, ulen);
	n = o_keepalive(o, 2, 0x0BADCAFEu, 0);
	n += o_cookie(o + n);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, n, NULL, 0);
	emit_raw("PROBE_ACK-b", C_POSITIVE, "probe-ack echoing nonce and COOKIE", NULL, udp, ulen);

	n = o_keepalive(o, 0, 0x01020304u, 0);
	n += o_cookie(o + n);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, n, NULL, 0);
	emit_raw("COOKIE_ECHO-a", C_POSITIVE, "keepalive echoing an address-validation COOKIE", NULL, udp, ulen);
}

/* ---------------------------------------------------------------------- */
/* negative vectors: each breaks exactly one rule (spec 4.4 / 5.4 order)   */
/* ---------------------------------------------------------------------- */
static uint8_t req_inner[64];
static size_t req_len;

static size_t mk_req(uint8_t *udp, const uint8_t *opts, size_t optlen)
{
	return encap(udp, SHIM_F_C, PROFILE_V1_LEGACY, opts, optlen, req_inner, req_len);
}

static size_t mk_inner(uint8_t *udp, int type, int variant, const void *var, size_t varlen,
		       void (*patch)(uint8_t *, size_t *), const uint8_t *opts, size_t optlen)
{
	uint8_t pkt[MAXPKT];
	struct fields f;
	size_t glen;
	base(&f, type, variant);
	glen = build(pkt, &f, var, varlen, NULL, 0);
	if (patch)
		patch(pkt, &glen);
	return encap(udp, SHIM_F_C, PROFILE_V1_LEGACY, opts, optlen, pkt, glen);
}

static void p_short(uint8_t *p, size_t *n) { (void)p; *n = 20; }
static void p_ver2(uint8_t *p, size_t *n) { (void)n; p[0] = (uint8_t)((p[0] & ~3) | 2); }
static void p_type21(uint8_t *p, size_t *n) { (void)n; p[0] = (uint8_t)((21 << 2) | 1); }
static void p_oct1(uint8_t *p, size_t *n) { (void)n; p[1] = 0x01; }
static void p_oct10(uint8_t *p, size_t *n) { (void)n; p[10] = 0x80; }
static void p_oct5b7(uint8_t *p, size_t *n) { (void)n; p[5] |= 0x80; }
static void p_oct0b7(uint8_t *p, size_t *n) { (void)n; p[0] |= 0x80; }
static void p_oct3(uint8_t *p, size_t *n) { (void)n; p[3] |= 0x08; }
static void p_hdr36(uint8_t *p, size_t *n) { (void)n; p[2] = 36; p[3] = 0; }
static void p_hdr35(uint8_t *p, size_t *n) { (void)n; p[2] = 35; p[3] = 0; }
static void p_hdr39(uint8_t *p, size_t *n) { (void)n; p[2] = 39; p[3] = 0; }
static void p_hdr57(uint8_t *p, size_t *n) { (void)n; p[2] = 57; p[3] = 0; }
static void p_type31(uint8_t *p, size_t *n) { (void)n; p[0] = (uint8_t)((31 << 2) | 1); }
static void p_hdrbig(uint8_t *p, size_t *n) { (void)n; p[2] = 41; p[3] = 0; }
static void p_nr70(uint8_t *p, size_t *n)
{
	/* nrelays = 70 with hdrlen = 38 + 20*70 = 1438 and a zero-filled list */
	memset(p + 38, 0, 1400);
	p[37] = 70;
	p[2] = (uint8_t)(1438 & 0xFF); p[3] = (uint8_t)(1438 >> 8);
	*n = 1438;
}
static void p_nr2short(uint8_t *p, size_t *n)
{
	/* nrelays 2 but hdrlen covers only one entry */
	p[37] = 2;
	(void)n;
}

static void negatives(void)
{
	uint8_t udp[MAXPKT], o[64], var[256];
	size_t n, ulen;
	struct fields f;

	base(&f, GMTP_PKT_REQUEST, 0);
	req_len = build(req_inner, &f, NULL, 0, NULL, 0);

	/* S1 */
	ulen = mk_req(udp, NULL, 0);
	emit_raw("NEG-S1-short", C_NEGATIVE, "UDP payload of 7 octets", "S1", udp, 7);
	/* S2 */
	ulen = mk_req(udp, NULL, 0); udp[0] = 0x0F; recsum(udp, ulen);
	emit_raw("NEG-S2-magic", C_NEGATIVE, "Magic0 0x0F", "S2", udp, ulen);
	/* S3 */
	ulen = mk_req(udp, NULL, 0); udp[2] = (uint8_t)(0x20 | (udp[2] & 0x0F)); recsum(udp, ulen);
	emit_raw("NEG-S3-sver2", C_NEGATIVE, "SVer 2", "S3", udp, ulen);
	/* S4 */
	ulen = mk_req(udp, NULL, 0); udp[2] |= 0x01; recsum(udp, ulen);
	emit_raw("NEG-S4-rsvflag", C_NEGATIVE, "reserved flag bit 0 set", "S4", udp, ulen);
	/* S5 */
	ulen = mk_req(udp, NULL, 0); udp[5] = 0x01; recsum(udp, ulen);
	emit_raw("NEG-S5-octet5", C_NEGATIVE, "reserved octet 5 = 0x01", "S5", udp, ulen);
	/* S6 */
	ulen = mk_req(udp, NULL, 0); udp[3] = 1; recsum(udp, ulen);
	emit_raw("NEG-S6-shimlen1", C_NEGATIVE, "Shim Len 1", "S6", udp, ulen);
	ulen = mk_req(udp, NULL, 0); udp[3] = 12; recsum(udp, ulen);
	emit_raw("NEG-S6-shimlen-over", C_NEGATIVE, "Shim Len 12 (48 octets) > UDP payload 44", "S6", udp, ulen);
	/* S7 */
	ulen = encap(udp, 0, PROFILE_V1_LEGACY, NULL, 0, req_inner, req_len);
	emit_raw("NEG-S7-C0", C_NEGATIVE, "C=0 (Shim Checksum absent; mandatory in SVer 1)", "S7", udp, ulen);
	/* S8 */
	ulen = mk_req(udp, NULL, 0); udp[ulen - 1] ^= 0x01;
	emit_raw("NEG-S8-csum", C_NEGATIVE, "one flipped bit in the flowname, checksum not updated", "S8", udp, ulen);
	/* S9 */
	n = o_keepalive(o, 0, 1, 0); n += o_pad_to4(o + n, n);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_V1_LEGACY, o, n, NULL, 0);
	emit_raw("NEG-S9-K1-profile1", C_NEGATIVE, "K=1 with Inner Profile 1", "S9", udp, ulen);
	ulen = encap(udp, SHIM_F_C, PROFILE_NONE, NULL, 0, req_inner, req_len);
	emit_raw("NEG-S9-K0-profile0", C_NEGATIVE, "K=0 with Inner Profile 0", "S9", udp, ulen);
	/* S10 */
	ulen = encap(udp, SHIM_F_C, 0x02, NULL, 0, req_inner, req_len);
	emit_raw("NEG-S10-profile2", C_NEGATIVE, "K=0 with unimplemented Inner Profile 2", "S10", udp, ulen);

	/* O1 */
	/* the octets after the bad Length are chosen so that a parser that accepted Length 1
	 * (advancing one octet) would find a valid PADN of Length 3 and reach the end of the options area */
	o[0] = OPT_PADN; o[1] = 1; o[2] = 3; o[3] = 0;
	ulen = mk_req(udp, o, 4);
	emit_raw("NEG-O1-len1", C_NEGATIVE, "PADN with Length 1 (followed by octets that would form a valid option if Length 1 were accepted)", "O1", udp, ulen);
	o[0] = OPT_PATH_TOKEN; o[1] = 10; memset(o + 2, 0xAA, 6);
	ulen = mk_req(udp, o, 8);
	emit_raw("NEG-O1-overrun", C_NEGATIVE, "PATH_TOKEN Length 10 in an 8-octet options area", "O1", udp, ulen);
	/* O2 */
	o[0] = 0x10; o[1] = 4; o[2] = 0; o[3] = 0;
	ulen = mk_req(udp, o, 4);
	emit_raw("NEG-O2-unknown", C_NEGATIVE, "unknown option type 0x10 (skip bit clear)", "O2", udp, ulen);
	o[0] = 0x11; o[1] = 4; o[2] = 0; o[3] = 0;
	ulen = mk_req(udp, o, 4);
	emit_raw("NEG-O2-unknown-odd", C_NEGATIVE, "unknown option type 0x11 (skip bit clear, low bit set)", "O2", udp, ulen);
	/* O3 */
	n = o_token(o); n += o_token(o + n); n += o_pad_to4(o + n, n);
	ulen = mk_req(udp, o, n);
	emit_raw("NEG-O3-dup-token", C_NEGATIVE, "two PATH_TOKEN options", "O3", udp, ulen);
	/* O4 */
	n = o_target4(o, "192.0.2.1", 61230); o[2] = 6; n += o_pad_to4(o + n, n);
	ulen = mk_req(udp, o, n);
	emit_raw("NEG-O4-target-fam6-len10", C_NEGATIVE, "TARGET family 6 with Length 10", "O4", udp, ulen);
	n = o_keepalive(o, 3, 1, 0); n += o_pad_to4(o + n, n);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, n, NULL, 0);
	emit_raw("NEG-O4-keepalive-kind3", C_NEGATIVE, "KEEPALIVE Kind 3", "O4", udp, ulen);
	o[0] = OPT_COOKIE; o[1] = 6; memset(o + 2, 0x11, 4); o[6] = OPT_PAD1; o[7] = OPT_PAD1;
	n = o_keepalive(o + 8, 0, 1, 0); n += 8; n += o_pad_to4(o + n, n);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, n, NULL, 0);
	emit_raw("NEG-O4-cookie-len6", C_NEGATIVE, "COOKIE with Length 6", "O4", udp, ulen);
	n = o_origin4(o, "10.0.0.2", 100); o[1] = 20;
	memset(o + 8, 0, 12);
	ulen = mk_req(udp, o, 20);
	emit_raw("NEG-O4-origin-fam4-len20", C_NEGATIVE, "ORIGIN family 4 with Length 20 (skip bit does not excuse a malformed known option)", "O4", udp, ulen);
	/* O6 (checked for K=1 before any inner parsing) */
	n = o_token(o); n += o_pad_to4(o + n, n);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, n, NULL, 0);
	emit_raw("NEG-O6-K1-no-keepalive", C_NEGATIVE, "K=1 message without a KEEPALIVE option", "O6", udp, ulen);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, 0, NULL, 0);
	emit_raw("NEG-O6-K1-bare-shim", C_NEGATIVE, "K=1 message that is only the 8-octet shim (exactly the minimum length: not S1)", "O6", udp, ulen);
	/* O5 */
	n = o_keepalive(o, 0, 1, 0); n += o_pad_to4(o + n, n);
	ulen = mk_req(udp, o, n);
	emit_raw("NEG-O5-keepalive-K0", C_NEGATIVE, "KEEPALIVE inside a K=0 REQUEST", "O5", udp, ulen);
	{
		struct gmtp_hdr_data d = {.tstamp = 1};
		n = o_target4(o, "192.0.2.1", 61230); n += o_pad_to4(o + n, n);
		ulen = mk_inner(udp, GMTP_PKT_DATA, 0, &d, sizeof(d), NULL, o, n);
		emit_raw("NEG-O5-target-in-data", C_NEGATIVE, "TARGET inside DATA", "O5", udp, ulen);
		n = o_unicast(o); n += o_pad_to4(o + n, n);
		ulen = mk_inner(udp, GMTP_PKT_DATA, 0, &d, sizeof(d), NULL, o, n);
		emit_raw("NEG-O5-unicast-in-data", C_NEGATIVE, "UNICAST inside DATA", "O5", udp, ulen);
	}
	n = o_channel(o, 1234);
	{
		struct gmtp_hdr_ack a = {.orig_tstamp = 1};
		ulen = mk_inner(udp, GMTP_PKT_ACK, 0, &a, sizeof(a), NULL, o, n);
	}
	emit_raw("NEG-O5-channel-port", C_NEGATIVE, "CHANNEL handle equal to neither sport nor dport", "O5", udp, ulen);
	n = o_addr6(o, 1, 0, "2001:db8::9");
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, n, NULL, 0);
	/* K=1 with ADDR6: O6 would fire first (no KEEPALIVE), so add one */
	n += o_keepalive(o + n, 0, 1, 0); n += o_pad_to4(o + n, n);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, n, NULL, 0);
	emit_raw("NEG-O5-addr6-K1", C_NEGATIVE, "ADDR6 inside a K=1 message", "O5", udp, ulen);

	/* P1..P6 */
	ulen = mk_inner(udp, GMTP_PKT_REQUEST, 0, NULL, 0, p_short, NULL, 0);
	emit_raw("NEG-P1-short", C_NEGATIVE, "inner packet of 20 octets", "P1", udp, ulen);
	ulen = mk_inner(udp, GMTP_PKT_REQUEST, 0, NULL, 0, p_ver2, NULL, 0);
	emit_raw("NEG-P2-version2", C_NEGATIVE, "version 2", "P2", udp, ulen);
	ulen = mk_inner(udp, GMTP_PKT_REQUEST, 0, NULL, 0, p_type21, NULL, 0);
	emit_raw("NEG-P3-type21", C_NEGATIVE, "type 21 (GMTP_PKT_CC, not carried over UDP)", "P3", udp, ulen);
	ulen = mk_inner(udp, GMTP_PKT_REQUEST, 0, NULL, 0, p_type31, NULL, 0);
	emit_raw("NEG-P3-type31", C_NEGATIVE, "type 31 (largest 5-bit value)", "P3", udp, ulen);
	ulen = mk_inner(udp, GMTP_PKT_REQUEST, 0, NULL, 0, p_oct0b7, NULL, 0);
	emit_raw("NEG-P4-octet0-bit7", C_NEGATIVE, "padding bit 7 of octet 0 set", "P4", udp, ulen);
	ulen = mk_inner(udp, GMTP_PKT_REQUEST, 0, NULL, 0, p_oct1, NULL, 0);
	emit_raw("NEG-P4-octet1", C_NEGATIVE, "padding octet 1 = 0x01", "P4", udp, ulen);
	ulen = mk_inner(udp, GMTP_PKT_REQUEST, 0, NULL, 0, p_oct3, NULL, 0);
	emit_raw("NEG-P4-octet3", C_NEGATIVE, "bit 11 of the hdrlen word set", "P4", udp, ulen);
	ulen = mk_inner(udp, GMTP_PKT_REQUEST, 0, NULL, 0, p_oct5b7, NULL, 0);
	emit_raw("NEG-P4-octet5-bit7", C_NEGATIVE, "padding bit 7 of octet 5 set", "P4", udp, ulen);
	ulen = mk_inner(udp, GMTP_PKT_REQUEST, 0, NULL, 0, p_oct10, NULL, 0);
	emit_raw("NEG-P4-octet10", C_NEGATIVE, "padding octet 10 = 0x80", "P4", udp, ulen);
	{
		struct gmtp_hdr_data d = {.tstamp = 1};
		ulen = mk_inner(udp, GMTP_PKT_DATA, 0, &d, sizeof(d), p_hdr36, NULL, 0);
		emit_raw("NEG-P5-hdrlen-min", C_NEGATIVE, "DATA with hdrlen 36 (< 40)", "P5", udp, ulen);
		ulen = mk_inner(udp, GMTP_PKT_REQUEST, 0, NULL, 0, p_hdr35, NULL, 0);
		emit_raw("NEG-P5-hdrlen-35", C_NEGATIVE, "REQUEST (no variable part) with hdrlen 35, one below the fixed header", "P5", udp, ulen);
		ulen = mk_inner(udp, GMTP_PKT_DATA, 0, &d, sizeof(d), p_hdr39, NULL, 0);
		emit_raw("NEG-P5-hdrlen-39", C_NEGATIVE, "DATA with hdrlen 39, one below the minimum 40", "P5", udp, ulen);
		ulen = mk_inner(udp, GMTP_PKT_DATA, 0, &d, sizeof(d), p_hdrbig, NULL, 0);
		emit_raw("NEG-P5-hdrlen-over", C_NEGATIVE, "DATA with hdrlen 41 > inner length 40", "P5", udp, ulen);
	}
	memset(var, 0, sizeof(var));
	{
		static uint8_t big[1500];
		memset(big, 0, sizeof(big));
		ulen = mk_inner(udp, GMTP_PKT_REGISTER_REPLY, 0, big, 2, p_nr70, NULL, 0);
	}
	emit_raw("NEG-P6-nrelays70", C_NEGATIVE, "REGISTER_REPLY with nrelays 70", "P6", udp, ulen);
	{
		struct fields g;
		uint8_t v2[64];
		base(&g, GMTP_PKT_ROUTE_NOTIFY, 0);
		memset(v2, 0, sizeof(v2));
		relay_list_var(v2, &g, 0, 1, NULL);
		ulen = mk_inner(udp, GMTP_PKT_ROUTE_NOTIFY, 0, v2, 22, p_nr2short, NULL, 0);
	}
	emit_raw("NEG-P6-hdrlen-short", C_NEGATIVE, "ROUTE_NOTIFY with nrelays 2 but hdrlen 58 (one entry)", "P6", udp, ulen);
	{
		struct fields g;
		uint8_t v2[64];
		base(&g, GMTP_PKT_ROUTE_NOTIFY, 0);
		memset(v2, 0, sizeof(v2));
		relay_list_var(v2, &g, 0, 1, NULL);
		ulen = mk_inner(udp, GMTP_PKT_ROUTE_NOTIFY, 0, v2, 22, p_hdr57, NULL, 0);
		emit_raw("NEG-P6-hdrlen-1short", C_NEGATIVE, "ROUTE_NOTIFY with one relay and hdrlen 57, one octet below 38 + 20", "P6", udp, ulen);
	}

	/* A1: ADDR6 semantic errors */
	{
		struct gmtp_hdr_delegate d;
		memset(&d, 0, sizeof(d));
		relay_entry(&d.relay, 0x81, 0);
		d.relay_port = htons(2000);
		n = o_addr6(o, 0, 0, "2001:db8::9");
		ulen = mk_inner(udp, GMTP_PKT_DELEGATE, 0, &d, sizeof(d), NULL, o, n);
		emit_raw("NEG-A1-field0", C_NEGATIVE, "ADDR6 field id 0", "A1", udp, ulen);
		n = o_addr6(o, 3, 0, "2001:db8::9");
		ulen = mk_inner(udp, GMTP_PKT_DELEGATE, 0, &d, sizeof(d), NULL, o, n);
		emit_raw("NEG-A1-field3-reserved", C_NEGATIVE, "ADDR6 field id 3 (reserved, reporter is relay-mediated)", "A1", udp, ulen);
		n = o_addr6(o, 2, 0, "ff18::1");
		ulen = mk_inner(udp, GMTP_PKT_DELEGATE, 0, &d, sizeof(d), NULL, o, n);
		emit_raw("NEG-A1-field-type", C_NEGATIVE, "ADDR6 field id 2 in a DELEGATE", "A1", udp, ulen);
		n = o_addr6(o, 1, 0, "2001:db8::9"); n += o_addr6(o + n, 1, 0, "2001:db8::a");
		ulen = mk_inner(udp, GMTP_PKT_DELEGATE, 0, &d, sizeof(d), NULL, o, n);
		emit_raw("NEG-A1-dup", C_NEGATIVE, "two ADDR6 for the same field and index", "A1", udp, ulen);
		d.relay.relay_ip = ip4("10.0.0.1");
		n = o_addr6(o, 1, 0, "2001:db8::9");
		ulen = mk_inner(udp, GMTP_PKT_DELEGATE, 0, &d, sizeof(d), NULL, o, n);
		emit_raw("NEG-A1-ipv4-nonzero", C_NEGATIVE, "ADDR6 field id 1 while relay_ip is not 0.0.0.0", "A1", udp, ulen);
	}
	{
		struct fields g;
		uint8_t v2[64];
		uint32_t zm[1] = {1};
		base(&g, GMTP_PKT_REGISTER_REPLY, 0);
		memset(v2, 0, sizeof(v2));
		relay_list_var(v2, &g, 0, 1, zm);
		n = o_addr6(o, 4, 1, "2001:db8::51");
		ulen = mk_inner(udp, GMTP_PKT_REGISTER_REPLY, 0, v2, 22, NULL, o, n);
		emit_raw("NEG-A1-index", C_NEGATIVE, "ADDR6 field id 4 index 1 with nrelays 1", "A1", udp, ulen);
	}
}

/* ---------------------------------------------------------------------- */
/* helpers for the vectors added in draft 3                                */
/* ---------------------------------------------------------------------- */

/* build shim + inner for one packet with explicit GMTP ports (flags: C, plus K never) */
static uint32_t pk_seq; /* 0: keep the default sequence number of base() */
static size_t pk(uint8_t *udp, int type, unsigned sport, unsigned dport, const void *var,
		 size_t varlen, const uint8_t *payload, size_t plen, const uint8_t *opts,
		 size_t optlen)
{
	uint8_t pkt[MAXPKT];
	struct fields f;
	size_t glen;
	base(&f, type, 0);
	f.sport = sport;
	f.dport = dport;
	if (pk_seq)
		f.seq = pk_seq;
	glen = build(pkt, &f, var, varlen, payload, plen);
	return encap(udp, SHIM_F_C, PROFILE_V1_LEGACY, opts, optlen, pkt, glen);
}

#define CLIENT_EP "198.51.100.7:40001"
#define REPORTER_EP "203.0.113.20:40002"
#define RELAY_EP "192.0.2.50:61230"
#define UPSTREAM_EP "192.0.2.1:61230"
#define PAIR_JSON(cport)                                                                          \
	"{\"h_r\": 49300, \"h_c\": 52113, \"client\": \"" CLIENT_EP "\", \"client_gmtp_port\": " cport \
	", \"reporter\": \"" REPORTER_EP "\", \"reporter_gmtp_port\": 61234}"
#define RELAY_CTX(from, cport)                                                                    \
	"{\"role\": \"relay\", \"from\": \"" from "\", \"pairings\": [" PAIR_JSON(cport) "]}"
#define ENDPOINT_CTX(from) "{\"role\": \"endpoint\", \"from\": \"" from "\"}"

static void emit_raw_ctx(const char *name, enum vclass cl, const char *desc, const char *rule,
			 const char *ctx, const uint8_t *udp, size_t ulen)
{
	head(name, cl, desc, rule);
	printf(",\n     \"context\": %s,\n     \"udp_payload_hex\": ", ctx);
	hex(udp, ulen);
	printf("}");
}

static void flow_hex(char *out)
{
	uint8_t fl[16];
	int i;
	fill(fl, 16, 0x10); /* base(): flowname of variant 0 */
	for (i = 0; i < 16; i++)
		sprintf(out + 2 * i, "%02x", fl[i]);
}

/* ---------------------------------------------------------------------- */
/* more boundary vectors (items 22, 19, 24 of review v2)                   */
/* ---------------------------------------------------------------------- */
static void boundaries_more(void)
{
	static uint8_t pkt[MAXPKT], payload[64], opts[64], udp[MAXPKT];
	struct fields f;
	size_t glen, optlen, ulen, i;
	uint32_t sum;

	/* CHANNEL on CLOSE (relay -> client, handle = sport = reporter handle H_r) */
	base(&f, GMTP_PKT_CLOSE, 0);
	f.sport = 49300; f.dport = 49200;
	glen = build(pkt, &f, NULL, 0, NULL, 0);
	optlen = o_channel(opts, 49300);
	optlen += o_pad_to4(opts + optlen, optlen);
	emit("BOUNDARY-CLOSE-channel", C_BOUNDARY,
	     "CLOSE on the reporter channel, relay to client (CHANNEL = sport = reporter handle 49300)",
	     NULL, &f, pkt, glen, opts, optlen, "CHANNEL(handle=49300)");

	/* CHANNEL on RESET (relay -> client) */
	base(&f, GMTP_PKT_RESET, 0);
	f.sport = 49300; f.dport = 49200;
	{
		struct gmtp_hdr_reset r;
		memset(&r, 0, sizeof(r));
		r.reset_code = GMTP_RESET_CODE_CLOSED;
		snprintf(f.var, sizeof(f.var), "{\"reset_code\": 1, \"reset_data\": [0, 0, 0]}");
		glen = build(pkt, &f, &r, sizeof(r), NULL, 0);
	}
	optlen = o_channel(opts, 49300);
	optlen += o_pad_to4(opts + optlen, optlen);
	emit("BOUNDARY-RESET-channel", C_BOUNDARY,
	     "RESET on the reporter channel, relay to client (CHANNEL = sport = reporter handle 49300)",
	     NULL, &f, pkt, glen, opts, optlen, "CHANNEL(handle=49300)");

	/* unknown option with the skip bit set: must be ignored (O2 accepts) */
	base(&f, GMTP_PKT_REQUEST, 0);
	glen = build(pkt, &f, NULL, 0, NULL, 0);
	opts[0] = 0x90; opts[1] = 4; opts[2] = 0xAB; opts[3] = 0xCD;
	emit("BOUNDARY-REQUEST-unknown-skip-option", C_BOUNDARY,
	     "REQUEST with an unknown option type 0x90 (skip bit set): ignored, datagram accepted",
	     NULL, &f, pkt, glen, opts, 4, "unknown 0x90 len 4");

	/* REQUESTNOTIFY of a client that is itself the reporter: max_nclients > 0, handle 0 */
	base(&f, GMTP_PKT_REQUESTNOTIFY, 0);
	f.sport = 2000; f.dport = 49200;
	{
		struct gmtp_hdr_reqnotify r;
		memset(&r, 0, sizeof(r));
		r.rn_code = GMTP_REQNOTIFY_CODE_OK;
		r.mcst_addr = 0;
		r.mcst_port = 0;
		fill(r.relay_id, 16, 0x32);
		r.reporter_addr = 0;
		r.reporter_port = 0;
		r.max_nclients = 5;
		snprintf(f.var, sizeof(f.var),
			 "{\"rn_code\": 0, \"mcst_addr\": \"0.0.0.0\", \"mcst_port\": 0, \"relay_id_seed\": 50, "
			 "\"reporter_addr\": \"0.0.0.0\", \"reporter_port\": 0, \"max_nclients\": 5}");
		glen = build(pkt, &f, &r, sizeof(r), NULL, 0);
	}
	emit("BOUNDARY-REQUESTNOTIFY-self-reporter", C_BOUNDARY,
	     "REQUESTNOTIFY, OK, unicast tree, max_nclients 5 and reporter_port 0: the client is elected reporter itself (8.5)",
	     NULL, &f, pkt, glen, NULL, 0, "");

	/* DATA whose Shim Checksum is 0x0000 before the 0xFFFF substitution */
	base(&f, GMTP_PKT_DATA, 0);
	{
		struct gmtp_hdr_data d = {.tstamp = 77u};
		fill(payload, 16, 0x21);
		glen = build(pkt, &f, &d, sizeof(d), payload, 16);
	}
	ulen = encap(udp, SHIM_F_C, PROFILE_V1_LEGACY, NULL, 0, pkt, glen);
	/* choose the last payload word so that the one's complement sum is 0xFFFF */
	udp[6] = udp[7] = 0;
	udp[ulen - 2] = udp[ulen - 1] = 0;
	sum = 0;
	for (i = 0; i + 1 < ulen; i += 2)
		sum += (uint32_t)(udp[i] << 8 | udp[i + 1]);
	while (sum >> 16)
		sum = (sum & 0xffff) + (sum >> 16);
	sum = 0xffffu - sum; /* word to add so that the folded sum is 0xFFFF */
	udp[ulen - 2] = (uint8_t)(sum >> 8);
	udp[ulen - 1] = (uint8_t)sum;
	recsum(udp, ulen);
	if (udp[6] != 0xff || udp[7] != 0xff) {
		fprintf(stderr, "csum-ffff vector failed: %02x%02x\n", udp[6], udp[7]);
		exit(1);
	}
	emit_raw("BOUNDARY-DATA-csum-ffff", C_BOUNDARY,
	     "DATA whose one's complement checksum is 0x0000, sent as 0xFFFF (6.3.2)", NULL, udp, ulen);

	/* the last option is a 2-octet PADN: its header ends exactly at the end of the shim (O1 boundary) */
	{
		uint8_t o2[32];
		size_t n;

		n = o_keepalive(o2, 0, 0x01020304u, 0);
		o2[n] = OPT_PADN; o2[n + 1] = 2; n += 2;
		ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o2, n, NULL, 0);
		emit_raw("BOUNDARY-KEEPALIVE-padn2-last", C_BOUNDARY,
		     "keepalive whose options end with a 2-octet PADN exactly at the shim end", NULL, udp, ulen);
	}
}

/* ---------------------------------------------------------------------- */
/* more negative vectors: sub-conditions of the rules, review v2 item 22   */
/* ---------------------------------------------------------------------- */
static void negatives_more(void)
{
	static uint8_t udp[MAXPKT], o[128], pkt[MAXPKT];
	size_t n, ulen;
	struct fields f;
	struct gmtp_hdr_ack ack = {.orig_tstamp = 1};
	struct gmtp_hdr_delegate d;
	struct gmtp_hdr_reqnotify rn;
	uint8_t v2[64], body[1200];
	uint32_t zm2[2] = {1, 1};

	base(&f, GMTP_PKT_REQUEST, 0);
	req_len = build(req_inner, &f, NULL, 0, NULL, 0);

	/* S2 / S4 / P2 / P4 single-bit sub-conditions */
	ulen = mk_req(udp, NULL, 0); udp[1] = 0x48; recsum(udp, ulen);
	emit_raw("NEG-S2-magic1", C_NEGATIVE, "Magic0 correct, Magic1 0x48", "S2", udp, ulen);
	ulen = mk_req(udp, NULL, 0); udp[2] |= 0x02; recsum(udp, ulen);
	emit_raw("NEG-S4-rsvflag-bit1", C_NEGATIVE, "reserved flag bit 1 set", "S4", udp, ulen);
	ulen = mk_inner(udp, GMTP_PKT_REQUEST, 0, NULL, 0, NULL, NULL, 0);
	{
		/* version 3 */
		udp[8] = (uint8_t)((udp[8] & ~3) | 3); recsum(udp, ulen);
	}
	emit_raw("NEG-P2-version3", C_NEGATIVE, "version 3", "P2", udp, ulen);
	ulen = mk_req(udp, NULL, 0); udp[8 + 5] |= 0x40; recsum(udp, ulen);
	emit_raw("NEG-P4-octet5-bit6", C_NEGATIVE, "padding bit 6 of octet 5 set", "P4", udp, ulen);
	ulen = mk_req(udp, NULL, 0); udp[8 + 11] = 0x01; recsum(udp, ulen);
	emit_raw("NEG-P4-octet11", C_NEGATIVE, "padding octet 11 = 0x01", "P4", udp, ulen);
	ulen = mk_req(udp, NULL, 0); udp[8 + 3] |= 0x80; recsum(udp, ulen);
	emit_raw("NEG-P4-octet3-bit15", C_NEGATIVE, "bit 15 of the hdrlen word set", "P4", udp, ulen);

	/* S8: a computed checksum of zero must be sent as 0xFFFF; 0x0000 is wrong */
	{
		struct gmtp_hdr_data dd = {.tstamp = 77u};
		uint8_t payload[16];
		uint32_t sum = 0;
		size_t i;
		base(&f, GMTP_PKT_DATA, 0);
		fill(payload, 16, 0x21);
		n = build(pkt, &f, &dd, sizeof(dd), payload, 16);
		ulen = encap(udp, SHIM_F_C, PROFILE_V1_LEGACY, NULL, 0, pkt, n);
		udp[6] = udp[7] = 0;
		udp[ulen - 2] = udp[ulen - 1] = 0;
		for (i = 0; i + 1 < ulen; i += 2)
			sum += (uint32_t)(udp[i] << 8 | udp[i + 1]);
		while (sum >> 16)
			sum = (sum & 0xffff) + (sum >> 16);
		sum = 0xffffu - sum;
		udp[ulen - 2] = (uint8_t)(sum >> 8);
		udp[ulen - 1] = (uint8_t)sum;
		udp[6] = udp[7] = 0x00; /* the wrong encoding of "sum is 0xFFFF" */
		emit_raw("NEG-S8-csum-zero-field", C_NEGATIVE,
			 "checksum computes to 0x0000 but the field holds 0x0000 instead of 0xFFFF", "S8", udp, ulen);
	}

	/* O1: truncated option header at the end of the shim */
	o[0] = OPT_PAD1; o[1] = OPT_PAD1; o[2] = OPT_PAD1; o[3] = OPT_PATH_TOKEN;
	ulen = mk_req(udp, o, 4);
	emit_raw("NEG-O1-trunc", C_NEGATIVE, "PATH_TOKEN type byte is the last octet of the shim (no Length)", "O1", udp, ulen);

	/* O4 sub-conditions */
	n = o_keepalive(o, 0, 1, 0); o[3] = 1; n += o_pad_to4(o + n, n);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, n, NULL, 0);
	emit_raw("NEG-O4-keepalive-rsv", C_NEGATIVE, "KEEPALIVE Reserved = 1", "O4", udp, ulen);
	n = o_keepalive(o, 0, 1, 5); n += o_pad_to4(o + n, n);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, n, NULL, 0);
	emit_raw("NEG-O4-keepalive-kind0-size", C_NEGATIVE, "KEEPALIVE Kind 0 with Size 5", "O4", udp, ulen);
	n = o_target4(o, "192.0.2.1", 61230); o[3] = 1; n += o_pad_to4(o + n, n);
	ulen = mk_req(udp, o, n);
	emit_raw("NEG-O4-target-rsv", C_NEGATIVE, "TARGET Reserved = 1", "O4", udp, ulen);
	n = o_target4(o, "192.0.2.1", 0); n += o_pad_to4(o + n, n);
	ulen = mk_req(udp, o, n);
	emit_raw("NEG-O4-target-port0", C_NEGATIVE, "TARGET UDP port 0", "O4", udp, ulen);
	n = o_channel(o, 0); n += o_pad_to4(o + n, n);
	ulen = mk_inner(udp, GMTP_PKT_ACK, 0, &ack, sizeof(ack), NULL, o, n);
	emit_raw("NEG-O4-channel-handle0", C_NEGATIVE, "CHANNEL handle 0", "O4", udp, ulen);
	o[0] = OPT_CHANNEL; o[1] = 6; o[2] = 0xC0; o[3] = 0x94; o[4] = 0; o[5] = 0; o[6] = OPT_PAD1; o[7] = OPT_PAD1;
	ulen = mk_inner(udp, GMTP_PKT_ACK, 0, &ack, sizeof(ack), NULL, o, 8);
	emit_raw("NEG-O4-channel-len6", C_NEGATIVE, "CHANNEL with Length 6", "O4", udp, ulen);
	o[0] = OPT_UNICAST; o[1] = 4; o[2] = 0; o[3] = 0;
	ulen = mk_req(udp, o, 4);
	emit_raw("NEG-O4-unicast-len4", C_NEGATIVE, "UNICAST with Length 4", "O4", udp, ulen);
	memset(d.relay.relay_id, 0, 16);
	memset(&d, 0, sizeof(d));
	n = o_addr6(o, 1, 0, "2001:db8::9"); o[1] = 22; memset(o + 20, 0, 2); n = 22; n += o_pad_to4(o + n, n);
	ulen = mk_inner(udp, GMTP_PKT_DELEGATE, 0, &d, sizeof(d), NULL, o, n);
	emit_raw("NEG-O4-addr6-len22", C_NEGATIVE, "ADDR6 with Length 22", "O4", udp, ulen);
	o[0] = OPT_PATH_TOKEN; o[1] = 12; memset(o + 2, 0xAA, 10);
	ulen = mk_req(udp, o, 12);
	emit_raw("NEG-O4-token-len12", C_NEGATIVE, "PATH_TOKEN with Length 12", "O4", udp, ulen);
	n = o_keepalive(o, 0, 1, 0);
	o[n] = OPT_COOKIE; o[n + 1] = 12; memset(o + n + 2, 0xBB, 10); n += 12; n += o_pad_to4(o + n, n);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, n, NULL, 0);
	emit_raw("NEG-O4-cookie-len12", C_NEGATIVE, "COOKIE with Length 12", "O4", udp, ulen);
	n = o_origin4(o, "10.0.0.2", 100); o[2] = 5;
	ulen = mk_req(udp, o, n);
	emit_raw("NEG-O4-origin-fam5", C_NEGATIVE, "ORIGIN family 5", "O4", udp, ulen);
	n = o_origin4(o, "10.0.0.2", 100); o[2] = 6;
	ulen = mk_req(udp, o, n);
	emit_raw("NEG-O4-origin-fam6-len8", C_NEGATIVE, "ORIGIN family 6 with Length 8", "O4", udp, ulen);
	n = o_origin4(o, "10.0.0.2", 6);
	ulen = mk_req(udp, o, n);
	emit_raw("NEG-O4-origin-proto6", C_NEGATIVE, "ORIGIN IP protocol 6 (not 100, 254 or 17)", "O4", udp, ulen);
	n = o_origin6(o, "2001:db8::2", 1);
	ulen = mk_req(udp, o, n);
	emit_raw("NEG-O4-origin6-proto1", C_NEGATIVE, "IPv6 ORIGIN with IP protocol 1", "O4", udp, ulen);

	/* O7: probe and probe-ack size rules (K=1) */
	memset(body, 0, sizeof(body));
	n = o_keepalive(o, 1, 0x000004B0u, 1200); n += o_pad_to4(o + n, n);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, n, body, 1000 - 8 - n);
	emit_raw("NEG-O7-probe-size-mismatch", C_NEGATIVE, "probe with Size 1200 in a 1000-octet datagram", "O7", udp, ulen);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, n, NULL, 0);
	emit_raw("NEG-O7-probe-size-nobody", C_NEGATIVE, "probe with Size 1200 and no probe body", "O7", udp, ulen);
	n = o_keepalive(o, 2, 0x000004B0u, 1200); n += o_pad_to4(o + n, n);
	ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, n, body, 100);
	emit_raw("NEG-O7-ack-body", C_NEGATIVE, "probe-ack followed by a probe body", "O7", udp, ulen);

	/* A1 sub-conditions */
	memset(&d, 0, sizeof(d));
	n = o_addr6(o, 1, 0, "2001:db8::9");
	ulen = mk_req(udp, o, n);
	emit_raw("NEG-A1-id1-in-request", C_NEGATIVE, "ADDR6 field id 1 in a REQUEST", "A1", udp, ulen);
	n = o_addr6(o, 2, 0, "ff18::1");
	ulen = mk_req(udp, o, n);
	emit_raw("NEG-A1-id2-in-request", C_NEGATIVE, "ADDR6 field id 2 in a REQUEST", "A1", udp, ulen);
	n = o_addr6(o, 4, 0, "2001:db8::51");
	ulen = mk_req(udp, o, n);
	emit_raw("NEG-A1-id4-in-request", C_NEGATIVE, "ADDR6 field id 4 in a REQUEST", "A1", udp, ulen);
	n = o_addr6(o, 5, 0, "2001:db8::51");
	ulen = mk_req(udp, o, n);
	emit_raw("NEG-A1-id5-in-request", C_NEGATIVE, "ADDR6 field id 5 in a REQUEST", "A1", udp, ulen);
	n = o_addr6(o, 6, 0, "2001:db8::51");
	ulen = mk_inner(udp, GMTP_PKT_DELEGATE, 0, &d, sizeof(d), NULL, o, n);
	emit_raw("NEG-A1-id6", C_NEGATIVE, "ADDR6 field id 6 (reserved)", "A1", udp, ulen);
	n = o_addr6(o, 255, 0, "2001:db8::51");
	ulen = mk_inner(udp, GMTP_PKT_DELEGATE, 0, &d, sizeof(d), NULL, o, n);
	emit_raw("NEG-A1-id255", C_NEGATIVE, "ADDR6 field id 255 (reserved)", "A1", udp, ulen);
	n = o_addr6(o, 1, 1, "2001:db8::9");
	ulen = mk_inner(udp, GMTP_PKT_DELEGATE, 0, &d, sizeof(d), NULL, o, n);
	emit_raw("NEG-A1-id1-index1", C_NEGATIVE, "ADDR6 field id 1 with Index 1", "A1", udp, ulen);
	memset(&rn, 0, sizeof(rn));
	fill(rn.relay_id, 16, 0x30);
	n = o_addr6(o, 2, 1, "ff18::1");
	ulen = mk_inner(udp, GMTP_PKT_REQUESTNOTIFY, 0, &rn, sizeof(rn), NULL, o, n);
	emit_raw("NEG-A1-id2-index1", C_NEGATIVE, "ADDR6 field id 2 with Index 1", "A1", udp, ulen);
	rn.mcst_addr = ip4("239.192.0.1");
	n = o_addr6(o, 2, 0, "ff18::1");
	ulen = mk_inner(udp, GMTP_PKT_REQUESTNOTIFY, 0, &rn, sizeof(rn), NULL, o, n);
	emit_raw("NEG-A1-id2-ipv4-nonzero", C_NEGATIVE, "ADDR6 field id 2 while mcst_addr is not 0.0.0.0", "A1", udp, ulen);
	{
		struct fields g;
		uint8_t pl[24];
		struct gmtp_hdr_relay r;
		base(&g, GMTP_PKT_REGISTER_REPLY, 0);
		memset(v2, 0, sizeof(v2));
		relay_list_var(v2, &g, 0, 2, zm2);
		n = o_addr6(o, 4, 2, "2001:db8::51");
		ulen = mk_inner(udp, GMTP_PKT_REGISTER_REPLY, 0, v2, 42, NULL, o, n);
		emit_raw("NEG-A1-id4-index-eq-nrelays", C_NEGATIVE, "ADDR6 field id 4 with Index 2 and nrelays 2", "A1", udp, ulen);
		memset(v2, 0, sizeof(v2));
		relay_list_var(v2, &g, 0, 1, NULL); /* relay_ip 10.0.0.1: not 0.0.0.0 */
		n = o_addr6(o, 4, 0, "2001:db8::51");
		ulen = mk_inner(udp, GMTP_PKT_REGISTER_REPLY, 0, v2, 22, NULL, o, n);
		emit_raw("NEG-A1-id4-ipv4-nonzero", C_NEGATIVE, "ADDR6 field id 4 while that relay_ip is not 0.0.0.0", "A1", udp, ulen);
		/* the non-zero relay_ip is the first of two entries (more octets follow it) */
		memset(v2, 0, sizeof(v2));
		relay_list_var(v2, &g, 0, 2, NULL);
		ulen = mk_inner(udp, GMTP_PKT_REGISTER_REPLY, 0, v2, 42, NULL, o, n);
		emit_raw("NEG-A1-id4-ipv4-nonzero-first-of-2", C_NEGATIVE, "ADDR6 field id 4 Index 0 while that relay_ip is not 0.0.0.0 and a second relay entry follows", "A1", udp, ulen);

		/* field id 5 without a relay entry in the payload; with a non-zero one; index 1 */
		n = o_addr6(o, 5, 0, "2001:db8::51");
		ulen = mk_inner(udp, GMTP_PKT_RELAYQUERY_REPLY, 0, NULL, 0, NULL, o, n);
		emit_raw("NEG-A1-id5-nopayload", C_NEGATIVE, "ADDR6 field id 5 and no relay entry in the payload", "A1", udp, ulen);
		{
			struct fields h;
			uint8_t pk2[MAXPKT];
			size_t gl;
			base(&h, GMTP_PKT_RELAYQUERY_REPLY, 0);
			relay_entry(&r, 0x60, ip4("10.0.0.1"));
			memcpy(pl, &r, 20);
			gl = build(pk2, &h, NULL, 0, pl, 20);
			ulen = encap(udp, SHIM_F_C, PROFILE_V1_LEGACY, o, n, pk2, gl);
			emit_raw("NEG-A1-id5-ipv4-nonzero", C_NEGATIVE, "ADDR6 field id 5 while the payload relay_ip is not 0.0.0.0", "A1", udp, ulen);
			relay_entry(&r, 0x60, 0);
			memcpy(pl, &r, 20);
			gl = build(pk2, &h, NULL, 0, pl, 20);
			n = o_addr6(o, 5, 1, "2001:db8::51");
			ulen = encap(udp, SHIM_F_C, PROFILE_V1_LEGACY, o, n, pk2, gl);
			emit_raw("NEG-A1-id5-index1", C_NEGATIVE, "ADDR6 field id 5 with Index 1", "A1", udp, ulen);
			/* a non-zero relay_ip with one more octet of payload after the entry */
			relay_entry(&r, 0x60, ip4("10.0.0.1"));
			memcpy(pl, &r, 20);
			pl[20] = 0x55;
			gl = build(pk2, &h, NULL, 0, pl, 21);
			n = o_addr6(o, 5, 0, "2001:db8::51");
			ulen = encap(udp, SHIM_F_C, PROFILE_V1_LEGACY, o, n, pk2, gl);
			emit_raw("NEG-A1-id5-ipv4-nonzero-trailing", C_NEGATIVE, "ADDR6 field id 5 with a non-zero relay_ip and one more payload octet after the entry", "A1", udp, ulen);
			relay_entry(&r, 0x60, 0);
			memcpy(pl, &r, 20);
			/* the payload holds 19 octets: one short of a relay entry */
			relay_entry(&r, 0x60, 0);
			memcpy(pl, &r, 20);
			gl = build(pk2, &h, NULL, 0, pl, 19);
			n = o_addr6(o, 5, 0, "2001:db8::51");
			ulen = encap(udp, SHIM_F_C, PROFILE_V1_LEGACY, o, n, pk2, gl);
			emit_raw("NEG-A1-id5-payload19", C_NEGATIVE, "ADDR6 field id 5 and a 19-octet payload (one octet short of a relay entry)", "A1", udp, ulen);
			/* odd hdrlen (one octet of header extension) and relay_ip 0.0.0.1 */
			memset(pl, 0, 20);
			pl[19] = 1;
			h.ext_len = 1;
			gl = build(pk2, &h, NULL, 0, pl, 20);
			h.ext_len = 0;
			ulen = encap(udp, SHIM_F_C, PROFILE_V1_LEGACY, o, n, pk2, gl);
			emit_raw("NEG-A1-id5-odd-hdrlen", C_NEGATIVE, "ADDR6 field id 5 with hdrlen 37 (odd) and a payload relay_ip of 0.0.0.1", "A1", udp, ulen);
			/* the same entry with relay_ip 0.0.0.0 and exactly 20 octets of payload is valid */
			pl[19] = 0;
			gl = build(pk2, &h, NULL, 0, pl, 20);
			ulen = encap(udp, SHIM_F_C, PROFILE_V1_LEGACY, o, n, pk2, gl);
			emit_raw("BOUNDARY-ADDR6-id5-payload20", C_BOUNDARY, "ADDR6 field id 5 with exactly one relay entry (20 octets) as payload, relay_ip 0.0.0.0", NULL, udp, ulen);
		}
	}

	/* O5 with a role: direction of the CHANNEL handle (8.5) */
	n = o_channel(o, 49200); n += o_pad_to4(o + n, n);
	ulen = pk(udp, GMTP_PKT_ACK, 49200, 49300, &ack, sizeof(ack), NULL, 0, o, n);
	emit_raw_ctx("NEG-O5-channel-dir-relay", C_NEGATIVE,
		     "relay receives a client ACK whose CHANNEL handle is its sport 49200, not the dport 49300",
		     "O5", RELAY_CTX(CLIENT_EP, "49200"), udp, ulen);
	n = o_channel(o, 49200); n += o_pad_to4(o + n, n);
	ulen = pk(udp, GMTP_PKT_ACK, 49300, 49200, &ack, sizeof(ack), NULL, 0, o, n);
	emit_raw_ctx("NEG-O5-channel-dir-endpoint", C_NEGATIVE,
		     "client receives from the relay a packet whose CHANNEL handle is its dport 49200, not the sport 49300",
		     "O5", ENDPOINT_CTX(RELAY_EP), udp, ulen);

	/* R1: relay-side handle table (8.5) */
	n = o_channel(o, 49999); n += o_pad_to4(o + n, n);
	ulen = pk(udp, GMTP_PKT_ACK, 49200, 49999, &ack, sizeof(ack), NULL, 0, o, n);
	emit_raw_ctx("NEG-R1-handle-unknown", C_NEGATIVE,
		     "relay receives a CHANNEL packet for handle 49999, which it never allocated",
		     "R1", RELAY_CTX(CLIENT_EP, "49200"), udp, ulen);
	n = o_channel(o, 49300); n += o_pad_to4(o + n, n);
	ulen = pk(udp, GMTP_PKT_ACK, 49200, 49300, &ack, sizeof(ack), NULL, 0, o, n);
	emit_raw_ctx("NEG-R1-handle-wrong-owner", C_NEGATIVE,
		     "relay receives a packet for handle 49300 from a UDP endpoint other than the client's",
		     "R1", RELAY_CTX("198.51.100.99:40001", "49200"), udp, ulen);
	ulen = pk(udp, GMTP_PKT_ACK, 49201, 49300, &ack, sizeof(ack), NULL, 0, o, n);
	emit_raw_ctx("NEG-R1-wrong-gmtp-port", C_NEGATIVE,
		     "relay receives a packet for handle 49300 from the client's endpoint but with another GMTP sport (49201, expected 49200)",
		     "R1", RELAY_CTX(CLIENT_EP, "49200"), udp, ulen);
	n = o_channel(o, 52113); n += o_pad_to4(o + n, n);
	ulen = pk(udp, GMTP_PKT_ACK, 61234, 52113, &ack, sizeof(ack), NULL, 0, o, n);
	emit_raw_ctx("NEG-R1-client-handle-from-client", C_NEGATIVE,
		     "relay receives a packet for the client handle H_c 52113 from the client instead of the reporter",
		     "R1", RELAY_CTX(CLIENT_EP, "49200"), udp, ulen);
}

/* ---------------------------------------------------------------------- */
/* scenario vectors: relay forwarding and reporter bootstrap (8.4, 8.5)    */
/* ---------------------------------------------------------------------- */
static void scn_forward(const char *name, const char *kind, const char *desc, const char *state,
			const char *from, const uint8_t *in, size_t inlen, const char *to,
			const uint8_t *out, size_t outlen)
{
	head(name, C_SCENARIO, desc, NULL);
	printf(", \"kind\": \"%s\",\n     \"relay_state\": %s,\n     \"from\": \"%s\",\n"
	       "     \"udp_payload_hex\": ", kind, state, from);
	hex(in, inlen);
	printf(",\n     \"forwarded_to\": \"%s\",\n     \"forwarded_udp_payload_hex\": ", to);
	hex(out, outlen);
	printf("}");
}

/* a reporter entry: <relay, h_c, reporter GMTP port>, the seq of the ELECT_REQUEST that created it, idle time */
#define ENT(hc, seq, idle) "{\"h_c\": " #hc ", \"seq\": " #seq ", \"idle_ms\": " #idle "}"
#define IDLE_TIMEOUT_MS 75000 /* 3 x KEEPALIVE_INTERVAL (25 s), spec 7.2 */

static void scn_boot(const char *name, const char *desc, const char *rule, int maxn, const char *entries,
		     const char *from, const uint8_t *in, size_t inlen, const char *action,
		     int code, const uint8_t *reply, size_t replylen)
{
	char fl[40];
	flow_hex(fl);
	head(name, C_SCENARIO, desc, rule);
	printf(", \"kind\": \"reporter-bootstrap\",\n     \"reporter_state\": {\"relay_endpoint\": \"" RELAY_EP
	       "\", \"local_gmtp_port\": 61234, \"flowname\": \"%s\", \"max_nclients\": %d, "
	       "\"idle_timeout_ms\": %d, \"entries\": [%s]},\n     \"from\": \"%s\",\n     \"udp_payload_hex\": ",
	       fl, maxn, IDLE_TIMEOUT_MS, entries, from);
	hex(in, inlen);
	printf(",\n     \"action\": \"%s\"", action);
	if (reply) {
		printf(",\n     \"elect_code\": %d,\n     \"reply_udp_payload_hex\": ", code);
		hex(reply, replylen);
	}
	printf("}");
}

/* client side of the reporter bootstrap (8.5 step 3a): REJECT and no answer */
#define CLIENT_JSON                                                                               \
	"{\"relay_endpoint\": \"" RELAY_EP "\", \"client_gmtp_port\": 49200, \"request_dport\": 2000, " \
	"\"h_r\": 49300, \"flowname\": \"%s\", \"elect_request_interval_ms\": 1000, "                \
	"\"elect_request_retries\": 3}"
#define RELAY_SETUP_JSON                                                                          \
	"{\"pairings\": [" PAIR_JSON("49200") "], \"setup_timeout_ms\": 10000, \"confirm_timeout_ms\": 10000, \"cooldown_ms\": 60000}"

static void scn_client_common(const char *name, const char *desc, const char *kcase)
{
	char fl[40];
	flow_hex(fl);
	head(name, C_SCENARIO, desc, NULL);
	printf(", \"kind\": \"client-bootstrap\", \"case\": \"%s\",\n     \"client_state\": " CLIENT_JSON ",\n"
	       "     \"relay_state\": " RELAY_SETUP_JSON, kcase, fl);
}

static void scn_client(void)
{
	static uint8_t req[MAXPKT], rpl_rep[MAXPKT], rpl_cli[MAXPKT], ackd[MAXPKT];
	uint8_t o[64], o2[64];
	size_t n, rl, a1, a2, al;
	struct gmtp_hdr_elect_request er;
	struct gmtp_hdr_elect_response rs;
	struct gmtp_hdr_ack ack = {.orig_tstamp = 1000u};
	int i;

	memset(&er, 0, sizeof(er));
	fill(er.relay_id, 16, 0x30);
	/* the client's first ELECT_REQUEST (and every retransmission: same bytes, same seq) */
	n = o_token(o); n += o_channel(o + n, 49300); n += o_pad_to4(o + n, n);
	pk_seq = 0;
	rl = pk(req, GMTP_PKT_ELECT_REQUEST, 49200, 49300, &er, sizeof(er), NULL, 0, o, n);
	/* the fallback ACK to the relay: no CHANNEL, dport = the REQUEST's dport */
	n = o_token(o); n += o_pad_to4(o + n, n);
	al = pk(ackd, GMTP_PKT_ACK, 49200, 2000, &ack, sizeof(ack), NULL, 0, o, n);

	/* the reporter's answer, as the relay receives it and as it forwards it: REJECT, then ACCEPT */
	for (i = 0; i < 2; i++) {
		int acc = i == 1;
		static uint8_t chan_ack[MAXPKT];
		size_t cl;

		memset(&rs, 0, sizeof(rs)); rs.elect_code = acc ? GMTP_ELECT_ACCEPT : GMTP_ELECT_REJECT;
		pk_seq = 1 + GMTP_PKT_ELECT_REQUEST;
		n = o_channel(o, 52113); n += o_pad_to4(o + n, n);
		a1 = pk(rpl_rep, GMTP_PKT_ELECT_RESPONSE, 61234, 52113, &rs, sizeof(rs), NULL, 0, o, n);
		n = o_channel(o2, 49300); n += o_pad_to4(o2 + n, n);
		a2 = pk(rpl_cli, GMTP_PKT_ELECT_RESPONSE, 49300, 49200, &rs, sizeof(rs), NULL, 0, o2, n);
		pk_seq = 0;
		/* ACCEPT: the next ACK goes through the channel */
		n = o_token(o); n += o_channel(o + n, 49300); n += o_pad_to4(o + n, n);
		cl = pk(chan_ack, GMTP_PKT_ACK, 49200, 49300, &ack, sizeof(ack), NULL, 0, o, n);
		scn_client_common(acc ? "CLIENT-ACCEPT" : "CLIENT-REJECT",
				  acc ? "the reporter answers ACCEPT: the relay forwards it to the client and stops the setup timer; the client keeps the reporter socket and sends its next ACK "
					"through the channel (dport H_r, CHANNEL H_r)"
				      : "the reporter answers REJECT: the relay forwards it to the client (sport H_r, dport the client's port) and marks the pairing failed "
					"(handles freed, not reused for 60 s); the client closes the reporter socket and its next ACK goes to the relay: dport = the REQUEST's dport 2000, no CHANNEL",
				  acc ? "accept" : "reject");
		printf(",\n     \"from\": \"" REPORTER_EP "\",\n     \"udp_payload_hex\": ");
		hex(rpl_rep, a1);
		printf(",\n     \"forwarded_to\": \"" CLIENT_EP "\",\n     \"forwarded_udp_payload_hex\": ");
		hex(rpl_cli, a2);
		if (acc)
			printf(",\n     \"client_action\": \"open-channel\","
			       "\n     \"relay_after_accept\": {\"pairing\": \"pending-confirm\", \"setup_timer_stopped\": true, \"confirm_timeout_ms\": 10000},"
			       "\n     \"relay_after\": {\"pairing\": \"established\", \"confirm_timer_stopped\": true},");
		else
			printf(",\n     \"client_action\": \"close-channel-fallback\","
			       "\n     \"relay_after\": {\"pairing\": \"failed\", \"handles_free\": true, \"handles_reusable_after_ms\": 60000},");
		printf("\n     \"client_next_ack_to\": \"" RELAY_EP "\",\n     \"client_next_ack_udp_payload_hex\": ");
		if (acc)
			hex(chan_ack, cl);
		else
			hex(ackd, al);
		printf("}");
	}

	/* no answer: 4 transmissions 1000 ms apart, then give up after one more interval */
	scn_client_common("CLIENT-NO-ANSWER",
			  "the client's ELECT_REQUEST is never answered (for example it was discarded by rule B1): it sends the identical datagram at 0, 1000, 2000 and 3000 ms, "
			  "gives up at 4000 ms, closes the reporter socket and sends its next ACK to the relay; the relay's setup timer (10000 ms) then marks the pairing failed",
			  "no-answer");
	printf(",\n     \"from\": \"" CLIENT_EP "\",\n     \"client_sends\": [");
	for (i = 0; i < 4; i++) {
		printf("%s{\"t_ms\": %d, \"to\": \"" RELAY_EP "\", \"udp_payload_hex\": ", i ? ",\n       " : "\n       ", i * 1000);
		hex(req, rl);
		printf("}");
	}
	printf("],\n     \"give_up_at_ms\": 4000,\n     \"client_action\": \"close-channel-fallback\","
	       "\n     \"relay_after\": {\"pairing\": \"failed\", \"handles_free\": true, \"handles_reusable_after_ms\": 60000, \"failed_by\": \"setup-timeout\"},"
	       "\n     \"client_next_ack_to\": \"" RELAY_EP "\",\n     \"client_next_ack_udp_payload_hex\": ");
	hex(ackd, al);
	printf("}");

	/* late ACCEPT after the client has given up (8.5 step 3a): client ignores it, fallback ACK fails the pairing */
	memset(&rs, 0, sizeof(rs)); rs.elect_code = GMTP_ELECT_ACCEPT;
	pk_seq = 1 + GMTP_PKT_ELECT_REQUEST;
	n = o_channel(o, 52113); n += o_pad_to4(o + n, n);
	a1 = pk(rpl_rep, GMTP_PKT_ELECT_RESPONSE, 61234, 52113, &rs, sizeof(rs), NULL, 0, o, n);
	n = o_channel(o2, 49300); n += o_pad_to4(o2 + n, n);
	a2 = pk(rpl_cli, GMTP_PKT_ELECT_RESPONSE, 49300, 49200, &rs, sizeof(rs), NULL, 0, o2, n);
	pk_seq = 0;
	scn_client_common("CLIENT-ACCEPT-AFTER-GIVE-UP",
			  "the client has already given up at 4000 ms; a late ACCEPT is forwarded at 5000 ms (still inside the relay's 10000 ms setup timer). "
			  "The client MUST ignore it and MUST NOT reopen the reporter socket; its next ACK is a fallback (dport 2000, no CHANNEL). "
			  "The relay had placed the pairing in pending-confirm when it forwarded ACCEPT, then fails the pairing on the fallback ACK and frees the handles for 60 s",
			  "late-accept");
	printf(",\n     \"from\": \"" REPORTER_EP "\",\n     \"client_sends\": [");
	for (i = 0; i < 4; i++) {
		printf("%s{\"t_ms\": %d, \"to\": \"" RELAY_EP "\", \"udp_payload_hex\": ", i ? ",\n       " : "\n       ", i * 1000);
		hex(req, rl);
		printf("}");
	}
	printf("],\n     \"give_up_at_ms\": 4000,\n     \"late_response_at_ms\": 5000,\n     \"udp_payload_hex\": ");
	hex(rpl_rep, a1);
	printf(",\n     \"forwarded_to\": \"" CLIENT_EP "\",\n     \"forwarded_udp_payload_hex\": ");
	hex(rpl_cli, a2);
	printf(",\n     \"client_action\": \"ignore-late-response\","
	       "\n     \"relay_after_accept\": {\"pairing\": \"pending-confirm\", \"setup_timer_stopped\": true, \"confirm_timeout_ms\": 10000},"
	       "\n     \"relay_after\": {\"pairing\": \"failed\", \"handles_free\": true, \"handles_reusable_after_ms\": 60000, \"failed_by\": \"fallback-ack\"},"
	       "\n     \"client_next_ack_to\": \"" RELAY_EP "\",\n     \"client_next_ack_udp_payload_hex\": ");
	hex(ackd, al);
	printf("}");
}

static void scenarios(void)
{
	static uint8_t in[MAXPKT], out[MAXPKT], o[128], o2[64];
	size_t n, n2, il, ol;
	struct gmtp_hdr_elect_request er;
	struct gmtp_hdr_elect_response rs;
	struct gmtp_hdr_ack ack = {.orig_tstamp = 1000u};


	memset(&er, 0, sizeof(er));
	fill(er.relay_id, 16, 0x30);
	er.max_nclients = 0; /* native clients send 0 (output.c:133) */

	/* client -> relay -> reporter: first ELECT_REQUEST; PATH_TOKEN and COOKIE stripped */
	n = o_token(o); n += o_cookie(o + n); n += o_channel(o + n, 49300);
	il = pk(in, GMTP_PKT_ELECT_REQUEST, 49200, 49300, &er, sizeof(er), NULL, 0, o, n);
	n2 = o_channel(o2, 52113); n2 += o_pad_to4(o2 + n2, n2);
	ol = pk(out, GMTP_PKT_ELECT_REQUEST, 52113, 61234, &er, sizeof(er), NULL, 0, o2, n2);
	scn_forward("RELAY-CH-client-ELECT_REQUEST", "relay-forward",
		    "relay forwards the client's first ELECT_REQUEST to the reporter: ports rewritten to H_c and the reporter's port, "
		    "CHANNEL rewritten to H_c, the client's PATH_TOKEN and COOKIE stripped, checksum recomputed",
		    "{\"pairings\": [" PAIR_JSON("null") "]}", CLIENT_EP, in, il, REPORTER_EP, out, ol);

	/* client ACK to the reporter with PATH_TOKEN, ORIGIN and COOKIE */
	n = o_token(o); n += o_origin4(o + n, "10.0.0.2", 100); n += o_cookie(o + n); n += o_channel(o + n, 49300);
	n += o_pad_to4(o + n, n);
	il = pk(in, GMTP_PKT_ACK, 49200, 49300, &ack, sizeof(ack), NULL, 0, o, n);
	n2 = o_channel(o2, 52113); n2 += o_pad_to4(o2 + n2, n2);
	ol = pk(out, GMTP_PKT_ACK, 52113, 61234, &ack, sizeof(ack), NULL, 0, o2, n2);
	scn_forward("RELAY-CH-client-ACK", "relay-forward",
		    "relay forwards a client ACK to the reporter; PATH_TOKEN, ORIGIN and COOKIE of the client's leg are not copied",
		    "{\"pairings\": [" PAIR_JSON("49200") "]}", CLIENT_EP, in, il, REPORTER_EP, out, ol);

	/* reporter -> relay -> client: ELECT_RESPONSE ACCEPT */
	memset(&rs, 0, sizeof(rs)); rs.elect_code = GMTP_ELECT_ACCEPT;
	n = o_token(o); n += o_channel(o + n, 52113); n += o_pad_to4(o + n, n);
	il = pk(in, GMTP_PKT_ELECT_RESPONSE, 61234, 52113, &rs, sizeof(rs), NULL, 0, o, n);
	n2 = o_channel(o2, 49300); n2 += o_pad_to4(o2 + n2, n2);
	ol = pk(out, GMTP_PKT_ELECT_RESPONSE, 49300, 49200, &rs, sizeof(rs), NULL, 0, o2, n2);
	scn_forward("RELAY-CH-reporter-ELECT_RESPONSE", "relay-forward",
		    "relay forwards the reporter's ELECT_RESPONSE to the client: sport H_r, dport the client's GMTP port, CHANNEL H_r, "
		    "the reporter's PATH_TOKEN stripped",
		    "{\"pairings\": [" PAIR_JSON("49200") "]}", REPORTER_EP, in, il, CLIENT_EP, out, ol);

	/* client CLOSE through the channel */
	n = o_cookie(o); n += o_channel(o + n, 49300); n += o_pad_to4(o + n, n);
	il = pk(in, GMTP_PKT_CLOSE, 49200, 49300, NULL, 0, NULL, 0, o, n);
	n2 = o_channel(o2, 52113); n2 += o_pad_to4(o2 + n2, n2);
	ol = pk(out, GMTP_PKT_CLOSE, 52113, 61234, NULL, 0, NULL, 0, o2, n2);
	scn_forward("RELAY-CH-client-CLOSE", "relay-forward",
		    "relay forwards the client's CLOSE of the reporter channel; the COOKIE is not copied",
		    "{\"pairings\": [" PAIR_JSON("49200") "]}", CLIENT_EP, in, il, REPORTER_EP, out, ol);

	/* unicast tree: DATA from the upstream hop, per-hop options not copied */
	{
		struct gmtp_hdr_data dd = {.tstamp = 1000u};
		uint8_t pl[16];
		fill(pl, 16, 0x47);
		n = o_origin4(o, "10.0.0.2", 100); n += o_cookie(o + n);
		o[n] = 0x90; o[n + 1] = 4; o[n + 2] = 1; o[n + 3] = 2; n += 4; n += o_pad_to4(o + n, n);
		il = pk(in, GMTP_PKT_DATA, 2001, 48000, &dd, sizeof(dd), pl, 16, o, n);
		ol = pk(out, GMTP_PKT_DATA, 2000, 49200, &dd, sizeof(dd), pl, 16, NULL, 0);
		scn_forward("RELAY-TREE-DATA", "tree-forward",
			    "unicast tree: the relay's own upstream REQUEST used dport 2001, so its upstream hop sends DATA with sport 2001 (dport 48000, the relay's socket); "
			    "the copy to the client gets sport = the client's REQUEST dport 2000, "
			    "dport = the client's sport 49200; ORIGIN, COOKIE and an unknown skip-bit option are not copied",
			    "{\"clients\": [{\"peer\": \"" CLIENT_EP "\", \"client_gmtp_port\": 49200, \"request_dport\": 2000}]}",
			    UPSTREAM_EP, in, il, CLIENT_EP, out, ol);
	}
	/* server CLOSE */
	n = o_origin4(o, "10.0.0.2", 100);
	il = pk(in, GMTP_PKT_CLOSE, 2001, 48000, NULL, 0, NULL, 0, o, n);
	ol = pk(out, GMTP_PKT_CLOSE, 2000, 49200, NULL, 0, NULL, 0, NULL, 0);
	scn_forward("RELAY-TREE-CLOSE", "tree-forward",
		    "unicast tree: the upstream hop's CLOSE (sport 2001, the dport of the relay's upstream REQUEST) reaches the client with the client's ports (sport 2000, dport 49200)",
		    "{\"clients\": [{\"peer\": \"" CLIENT_EP "\", \"client_gmtp_port\": 49200, \"request_dport\": 2000}]}",
		    UPSTREAM_EP, in, il, CLIENT_EP, out, ol);
	/* server RESET */
	{
		struct gmtp_hdr_reset r;
		memset(&r, 0, sizeof(r));
		r.reset_code = GMTP_RESET_CODE_CLOSED;
		il = pk(in, GMTP_PKT_RESET, 2001, 48000, &r, sizeof(r), NULL, 0, NULL, 0);
		ol = pk(out, GMTP_PKT_RESET, 2000, 49200, &r, sizeof(r), NULL, 0, NULL, 0);
		scn_forward("RELAY-TREE-RESET", "tree-forward",
			    "unicast tree: the upstream hop's RESET (sport 2001, the dport of the relay's upstream REQUEST) reaches the client with the client's ports (sport 2000, dport 49200)",
			    "{\"clients\": [{\"peer\": \"" CLIENT_EP "\", \"client_gmtp_port\": 49200, \"request_dport\": 2000}]}",
			    UPSTREAM_EP, in, il, CLIENT_EP, out, ol);
	}
	/* REQUESTNOTIFY: relay-originated answer to a REQUEST with UNICAST */
	{
		struct gmtp_hdr_reqnotify r;
		n = o_token(o); n += o_target4(o + n, "192.0.2.1", 61230); n += o_unicast(o + n);
		n += o_pad_to4(o + n, n);
		il = pk(in, GMTP_PKT_REQUEST, 49200, 2000, NULL, 0, NULL, 0, o, n);
		memset(&r, 0, sizeof(r));
		r.rn_code = GMTP_REQNOTIFY_CODE_OK;
		fill(r.relay_id, 16, 0x30);
		n2 = o_cookie(o2); n2 += o_pad_to4(o2 + n2, n2);
		ol = pk(out, GMTP_PKT_REQUESTNOTIFY, 2000, 49200, &r, sizeof(r), NULL, 0, o2, n2);
		scn_forward("RELAY-TREE-REQUESTNOTIFY", "relay-answer",
			    "unicast tree: the relay answers a REQUEST (with UNICAST) from sport 49200 to dport 2000 with a REQUESTNOTIFY "
			    "from sport 2000 to dport 49200, mcst_addr 0.0.0.0 and mcst_port 0, and a COOKIE",
			    "{\"clients\": [{\"peer\": \"" CLIENT_EP "\", \"client_gmtp_port\": 49200, \"request_dport\": 2000}]}",
			    CLIENT_EP, in, il, CLIENT_EP, out, ol);
	}

	/* reporter bootstrap (8.5 step 4, 6.4 stage 3). The ELECT_REQUEST has seq 15 (default of its type) */
	{
		static uint8_t acc[MAXPKT], rej[MAXPKT];
		size_t al, rl;

		pk_seq = 0;
		n = o_channel(o, 52113); n += o_pad_to4(o + n, n);
		il = pk(in, GMTP_PKT_ELECT_REQUEST, 52113, 61234, &er, sizeof(er), NULL, 0, o, n);
		n2 = o_channel(o2, 52113); n2 += o_pad_to4(o2 + n2, n2);
		pk_seq = 1 + GMTP_PKT_ELECT_REQUEST; /* the reply copies the request's seq (output.c:608) */
		memset(&rs, 0, sizeof(rs)); rs.elect_code = GMTP_ELECT_ACCEPT;
		al = pk(acc, GMTP_PKT_ELECT_RESPONSE, 61234, 52113, &rs, sizeof(rs), NULL, 0, o2, n2);
		rs.elect_code = GMTP_ELECT_REJECT;
		rl = pk(rej, GMTP_PKT_ELECT_RESPONSE, 61234, 52113, &rs, sizeof(rs), NULL, 0, o2, n2);
		pk_seq = 0;
		scn_boot("BOOT-accept-new",
			 "reporter with capacity 2 and no entries receives the first forwarded ELECT_REQUEST (sport H_c 52113, CHANNEL 52113) from its relay: "
			 "creates the entry <relay, 52113, 61234> and answers ACCEPT with CHANNEL 52113",
			 NULL, 2, "", RELAY_EP, in, il, "create-entry", GMTP_ELECT_ACCEPT, acc, al);
		scn_boot("BOOT-accept-retransmit",
			 "the same ELECT_REQUEST again (same seq) while its entry is live: no second entry is made, ACCEPT is repeated",
			 NULL, 2, ENT(52113, 15, 1000), RELAY_EP, in, il, "existing-entry", GMTP_ELECT_ACCEPT, acc, al);
		scn_boot("BOOT-retransmit-idle-74999",
			 "the entry has been idle 74999 ms, one ms below IDLE_TIMEOUT (75000 ms): still live, the retransmission (same seq) gets ACCEPT again",
			 NULL, 1, ENT(52113, 15, 74999), RELAY_EP, in, il, "existing-entry", GMTP_ELECT_ACCEPT, acc, al);
		scn_boot("BOOT-expired-idle-75000",
			 "the entry with the same H_c and seq has been idle 75000 ms = IDLE_TIMEOUT: it has expired, so this ELECT_REQUEST is a new one (capacity 1 is free again)",
			 NULL, 1, ENT(52113, 15, 75000), RELAY_EP, in, il, "create-entry", GMTP_ELECT_ACCEPT, acc, al);
		scn_boot("BOOT-expired-frees-capacity",
			 "capacity 1 with one entry idle 80000 ms (expired): it no longer counts, a new client is accepted",
			 NULL, 1, ENT(40001, 15, 80000), RELAY_EP, in, il, "create-entry", GMTP_ELECT_ACCEPT, acc, al);
		scn_boot("BOOT-replace-different-seq",
			 "a live entry with the same H_c but another seq (the relay reused the handle for a new client): not a retransmission, the old entry is replaced "
			 "and ACCEPT is sent; at capacity 1 the replaced entry does not count",
			 NULL, 1, ENT(52113, 99, 1000), RELAY_EP, in, il, "replace-entry", GMTP_ELECT_ACCEPT, acc, al);
		scn_boot("BOOT-accept-capacity1",
			 "reporter with capacity 1 and no entries: ACCEPT, the entry is created",
			 NULL, 1, "", RELAY_EP, in, il, "create-entry", GMTP_ELECT_ACCEPT, acc, al);
		scn_boot("BOOT-reject-capacity1-full",
			 "reporter with capacity 1 and one live entry for another client: REJECT, no entry is created",
			 NULL, 1, ENT(40001, 15, 1000), RELAY_EP, in, il, "reject", GMTP_ELECT_REJECT, rej, rl);
		scn_boot("BOOT-reject-full",
			 "reporter with capacity 2 and 2 live entries (neither is 52113): REJECT, no entry is created",
			 NULL, 2, ENT(40001, 15, 1000) ", " ENT(40002, 15, 1000), RELAY_EP, in, il, "reject", GMTP_ELECT_REJECT, rej, rl);
		scn_boot("BOOT-reject-not-reporter",
			 "client that is not a reporter (max_nclients 0 from its REQUESTNOTIFY, as in native gmtp_v4_reporter_rcv_elect_request): REJECT",
			 NULL, 0, "", RELAY_EP, in, il, "reject", GMTP_ELECT_REJECT, rej, rl);
	}
	scn_boot("BOOT-discard-wrong-source",
		 "ELECT_REQUEST with CHANNEL from a UDP endpoint that is not the reporter's relay: discarded, no entry",
		 "B1", 2, "", "203.0.113.99:61230", in, il, "discard", -1, NULL, 0);
	/* without CHANNEL */
	il = pk(in, GMTP_PKT_ELECT_REQUEST, 52113, 61234, &er, sizeof(er), NULL, 0, NULL, 0);
	scn_boot("BOOT-discard-no-channel",
		 "unmatched ELECT_REQUEST without a CHANNEL option from the relay: discarded (only a channel packet creates an entry)",
		 "B1", 2, "", RELAY_EP, in, il, "discard", -1, NULL, 0);
	{
		struct gmtp_hdr_elect_response er2;
		memset(&er2, 0, sizeof(er2));
		n = o_channel(o, 52113); n += o_pad_to4(o + n, n);
		il = pk(in, GMTP_PKT_ELECT_RESPONSE, 52113, 61234, &er2, sizeof(er2), NULL, 0, o, n);
	}
	scn_boot("BOOT-discard-not-elect-request",
		 "an unmatched ELECT_RESPONSE (type 15) with CHANNEL from the relay: only an ELECT_REQUEST (type 14) starts a bootstrap, so it is discarded",
		 "B1", 2, "", RELAY_EP, in, il, "discard", -1, NULL, 0);
	n = o_channel(o, 52113); n += o_pad_to4(o + n, n);
	il = pk(in, GMTP_PKT_ELECT_REQUEST, 52113, 61240, &er, sizeof(er), NULL, 0, o, n);
	scn_boot("BOOT-discard-wrong-port",
		 "ELECT_REQUEST for GMTP port 61240, which is not a reporter socket of this endpoint: discarded",
		 "B1", 2, "", RELAY_EP, in, il, "discard", -1, NULL, 0);
	{
		struct fields g;
		uint8_t pkt2[MAXPKT];
		size_t gl;
		base(&g, GMTP_PKT_ELECT_REQUEST, 1); /* another flowname */
		g.sport = 52113; g.dport = 61234;
		gl = build(pkt2, &g, &er, sizeof(er), NULL, 0);
		il = encap(in, SHIM_F_C, PROFILE_V1_LEGACY, o, n, pkt2, gl);
	}
	scn_boot("BOOT-discard-flowname",
		 "ELECT_REQUEST whose flowname is not the reporter's flow: discarded",
		 "B1", 2, "", RELAY_EP, in, il, "discard", -1, NULL, 0);
	scn_client();
}

int main(void)
{
	const uint16_t one = 1;

	if (*(const uint8_t *)&one != 1) {
		fprintf(stderr, "Profile 1 vectors must be generated on a little-endian host\n");
		return 1;
	}

	printf("{\n  \"spec\": \"docs/spec/gmtp-over-udp.md\",\n"
	       "  \"source_header\": \"linux/patches/host-linux-net-next-latest/include/uapi/linux/gmtp.h\",\n"
	       "  \"note\": \"Generated by gen_vectors.c; do not edit by hand. Re-run regen.sh.\",\n"
	       "  \"vectors\": [");
	positives();
	controls();
	legacies();
	boundaries();
	boundaries_more();
	negatives();
	negatives_more();
	scenarios();
	printf("\n  ],\n  \"counts\": {\"positive\": %d, \"conditional\": %d, \"legacy\": %d, "
	       "\"boundary\": %d, \"negative\": %d, \"scenario\": %d}\n}\n",
	       n_class[C_POSITIVE], n_class[C_CONDITIONAL], n_class[C_LEGACY], n_class[C_BOUNDARY],
	       n_class[C_NEGATIVE], n_class[C_SCENARIO]);
	return 0;
}
