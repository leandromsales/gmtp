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
 *   positive  two per packet type (21 types); expect accept, except the
 *             four types today's endpoints do not implement (rule P7)
 *   legacy    "kernel-emitted legacy": version-0 packets built like the
 *             kernel senders that never set gh->version (spec 5.1, N9),
 *             with the gateway-normalized GMTP-UDP form (spec 9.2)
 *   boundary  size/count limits and IPv6/ADDR6/CHANNEL/UNICAST forms
 *   negative  one or more per MUST-discard rule of spec 4.4 / 5.4,
 *             each breaking exactly one rule (expect discard + rule id)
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
	"DELEGATE", "DELEGATE_REPLY",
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
static int n_class[4];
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

enum vclass { C_POSITIVE, C_LEGACY, C_BOUNDARY, C_NEGATIVE };
static const char *class_name[] = {"positive", "legacy", "boundary", "negative"};

static void head(const char *name, enum vclass cl, const char *desc, const char *rule)
{
	printf("%s\n    {\"name\": \"%s\", \"class\": \"%s\", \"description\": \"%s\", "
	       "\"expect\": \"%s\"",
	       first_vec ? "" : ",", name, class_name[cl], desc, rule ? "discard" : "accept");
	if (rule)
		printf(", \"rule\": \"%s\"", rule);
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

	for (type = 0; type < GMTP_NR_PKT_TYPES; type++) {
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
				r->rn_code = v ? GMTP_REQNOTIFY_CODE_WAIT : GMTP_REQNOTIFY_CODE_OK;
				r->mcst_addr = v ? 0 : ip4("239.192.0.1");
				r->mcst_port = v ? 0 : htons(2000);
				fill(r->relay_id, 16, (uint8_t)(0x30 + v));
				r->reporter_addr = 0;
				r->reporter_port = htons(v ? 0 : 49300);
				r->max_nclients = v ? 0 : 5;
				varlen = sizeof(*r);
				snprintf(f.var, sizeof(f.var),
					 "{\"rn_code\": %d, \"mcst_addr\": \"%s\", \"mcst_port\": %d, "
					 "\"relay_id_seed\": %d, \"reporter_addr\": \"0.0.0.0\", "
					 "\"reporter_port\": %d, \"max_nclients\": %d}",
					 v ? 1 : 0, v ? "0.0.0.0" : "239.192.0.1", v ? 0 : 2000,
					 0x30 + v, v ? 0 : 49300, v ? 0 : 5);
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
				rule = "P7"; /* well-formed, but no endpoint implements the type (5.4) */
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
				 rule ? "; well-formed but not implemented by today's endpoints" : "");
			emit(name, C_POSITIVE, desc, rule, &f, pkt, glen, opts, optlen, optdesc);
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
	o[0] = OPT_PADN; o[1] = 1; o[2] = OPT_PAD1; o[3] = OPT_PAD1;
	ulen = mk_req(udp, o, 4);
	emit_raw("NEG-O1-len1", C_NEGATIVE, "PADN with Length 1", "O1", udp, ulen);
	o[0] = OPT_PATH_TOKEN; o[1] = 10; memset(o + 2, 0xAA, 6);
	ulen = mk_req(udp, o, 8);
	emit_raw("NEG-O1-overrun", C_NEGATIVE, "PATH_TOKEN Length 10 in an 8-octet options area", "O1", udp, ulen);
	/* O2 */
	o[0] = 0x10; o[1] = 4; o[2] = 0; o[3] = 0;
	ulen = mk_req(udp, o, 4);
	emit_raw("NEG-O2-unknown", C_NEGATIVE, "unknown option type 0x10 (skip bit clear)", "O2", udp, ulen);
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
	emit_raw("NEG-P3-type21", C_NEGATIVE, "type 21 (GMTP_PKT_INVALID)", "P3", udp, ulen);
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
	/* P7 */
	ulen = mk_inner(udp, GMTP_PKT_DATAPULL_REQUEST, 0, NULL, 0, NULL, NULL, 0);
	emit_raw("NEG-P7-unimplemented", C_NEGATIVE, "DATAPULL_REQUEST, a type no endpoint implements", "P7", udp, ulen);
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
	negatives();
	printf("\n  ],\n  \"counts\": {\"positive\": %d, \"legacy\": %d, \"boundary\": %d, \"negative\": %d}\n}\n",
	       n_class[C_POSITIVE], n_class[C_LEGACY], n_class[C_BOUNDARY], n_class[C_NEGATIVE]);
	return 0;
}
