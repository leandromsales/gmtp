/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gen_vectors.c - GMTP-over-UDP golden vectors (docs/spec/gmtp-over-udp.md)
 *
 * Builds every GMTP v1 packet type with the REAL kernel uapi structs from
 * linux/patches/host-linux-net-next-latest/include/uapi/linux/gmtp.h,
 * assigning each field the way the kernel does (gmtp/common/net/gmtp/
 * output.c, gmtp-inter/build.c): ports and IPv4 addresses are already in
 * network byte order, sequence numbers, rates and timestamps are stored
 * in host byte order. The bytes are therefore the wire image that the
 * reference implementation emits on a little-endian GCC target
 * (x86-64, AArch64), which is what Profile 1 ("GMTP v1 legacy layout")
 * of the spec freezes. The generator refuses to run on a big-endian
 * host, because there the structs would produce a different image.
 *
 * It then prepends the GMTP-UDP shim (spec section 4) and prints
 * vectors.json on stdout. check_vectors.py re-derives every byte from the
 * spec tables alone, without these structs, as an independent check.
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

#define MAXPKT 2048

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

/* builds shim + opts + inner into out; returns total length */
static size_t encap(uint8_t *out, int flags, int profile, const uint8_t *opts,
		    size_t optlen, const uint8_t *inner, size_t innerlen)
{
	size_t shimlen = 8 + optlen;
	if (shimlen % 4) {
		fprintf(stderr, "options not padded\n");
		exit(1);
	}
	out[0] = SHIM_MAGIC0;
	out[1] = SHIM_MAGIC1;
	out[2] = (uint8_t)(SHIM_VERSION << 4 | flags);
	out[3] = (uint8_t)(shimlen / 4);
	out[4] = (uint8_t)profile;
	out[5] = 0;
	out[6] = out[7] = 0;
	memcpy(out + 8, opts, optlen);
	memcpy(out + shimlen, inner, innerlen);
	if (flags & SHIM_F_C) {
		uint16_t c = inet_csum(out, shimlen + innerlen);
		out[6] = (uint8_t)(c >> 8);
		out[7] = (uint8_t)c;
	}
	return shimlen + innerlen;
}

/* ---------- JSON helpers ---------- */
static int first_vec = 1;
static void hex(const uint8_t *p, size_t n)
{
	size_t i;
	putchar('"');
	for (i = 0; i < n; i++)
		printf("%02x", p[i]);
	putchar('"');
}

struct fields {
	int type, hdrlen, server_rtt, pull, relay;
	unsigned sport, dport;
	uint32_t seq, transm_r;
	uint8_t flowname[16];
	char var[1024]; /* JSON object text for the variable part */
	size_t payload_len;
};

static void emit(const char *name, const char *desc, const struct fields *f,
		 const uint8_t *gmtp, size_t glen, int flags, const uint8_t *opts,
		 size_t optlen, const char *optdesc)
{
	uint8_t udp[MAXPKT + 256];
	size_t ulen = encap(udp, flags, glen ? PROFILE_V1_LEGACY : PROFILE_NONE,
			    opts, optlen, gmtp, glen);
	printf("%s\n    {\"name\": \"%s\", \"description\": \"%s\",", first_vec ? "" : ",",
	       name, desc);
	first_vec = 0;
	if (f) {
		int i;
		printf("\n     \"gmtp\": {\"version\": 1, \"type\": %d, \"type_name\": \"%s\", "
		       "\"hdrlen\": %d, \"server_rtt\": %d, \"pull\": %d, \"relay\": %d, "
		       "\"sport\": %u, \"dport\": %u, \"seq\": %u, \"transm_r\": %u, \"flowname\": \"",
		       f->type, type_name[f->type], f->hdrlen, f->server_rtt, f->pull, f->relay,
		       f->sport, f->dport, f->seq, f->transm_r);
		for (i = 0; i < 16; i++)
			printf("%02x", f->flowname[i]);
		printf("\", \"variable\": %s, \"payload_len\": %zu},", f->var, f->payload_len);
		printf("\n     \"native_ip_payload_hex\": ");
		hex(gmtp, glen);
		putchar(',');
	}
	printf("\n     \"shim\": {\"flags\": \"%s%s\", \"profile\": %d, \"shim_len_words\": %zu, "
	       "\"options\": \"%s\"},",
	       (flags & SHIM_F_K) ? "K" : "", (flags & SHIM_F_C) ? "C" : "",
	       glen ? PROFILE_V1_LEGACY : PROFILE_NONE, (8 + optlen) / 4, optdesc);
	printf("\n     \"udp_payload_hex\": ");
	hex(udp, ulen);
	printf("}");
}

/* ---------- GMTP builder: mirrors gmtp_transmit_skb() field assignment ---------- */
static size_t build(uint8_t *buf, struct fields *f, const void *var, size_t varlen,
		    const uint8_t *payload, size_t plen)
{
	struct gmtp_hdr *gh = (struct gmtp_hdr *)buf;
	size_t hl = sizeof(*gh) + varlen;
	memset(buf, 0, hl + plen);
	gh->version = GMTP_VERSION;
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

static void relay_entry(struct gmtp_hdr_relay *r, uint8_t seed, const char *ip)
{
	fill(r->relay_id, 16, seed);
	r->relay_ip = ip4(ip);
}

int main(void)
{
	const uint16_t one = 1;
	uint8_t pkt[MAXPKT], var[1024], payload[256], opts[64];
	struct fields f;
	int type, v;
	char name[64], desc[256];

	if (*(const uint8_t *)&one != 1) {
		fprintf(stderr, "Profile 1 vectors must be generated on a little-endian host\n");
		return 1;
	}

	printf("{\n  \"spec\": \"docs/spec/gmtp-over-udp.md\",\n"
	       "  \"source_header\": \"linux/patches/host-linux-net-next-latest/include/uapi/linux/gmtp.h\",\n"
	       "  \"note\": \"Generated by gen_vectors.c; do not edit by hand. Re-run regen.sh.\",\n"
	       "  \"vectors\": [");

	for (type = 0; type < GMTP_NR_PKT_TYPES; type++) {
		for (v = 0; v < 2; v++) {
			size_t varlen = 0, plen = 0, glen, optlen = 0;
			const char *optdesc = "";
			int flags = v ? SHIM_F_C : 0;
			base(&f, type, v);
			memset(var, 0, sizeof(var));
			switch (type) {
			case GMTP_PKT_REQUESTNOTIFY: {
				struct gmtp_hdr_reqnotify *r = (void *)var;
				r->rn_code = v ? GMTP_REQNOTIFY_CODE_WAIT : GMTP_REQNOTIFY_CODE_OK;
				r->mcst_addr = v ? 0 : ip4("239.192.0.1");
				r->mcst_port = v ? 0 : htons(2000);
				fill(r->relay_id, 16, (uint8_t)(0x30 + v));
				r->reporter_addr = ip4(v ? "0.0.0.0" : "10.0.1.20");
				r->reporter_port = htons(v ? 0 : 49300);
				r->max_nclients = v ? 0 : 5;
				varlen = sizeof(*r);
				snprintf(f.var, sizeof(f.var),
					 "{\"rn_code\": %d, \"mcst_addr\": \"%s\", \"mcst_port\": %d, "
					 "\"relay_id_seed\": %d, \"reporter_addr\": \"%s\", "
					 "\"reporter_port\": %d, \"max_nclients\": %d}",
					 v ? 1 : 0, v ? "0.0.0.0" : "239.192.0.1", v ? 0 : 2000,
					 0x30 + v, v ? "0.0.0.0" : "10.0.1.20", v ? 0 : 49300, v ? 0 : 5);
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
				struct gmtp_hdr_register_reply *r = (void *)var;
				struct gmtp_hdr_relay *list;
				int n = type == GMTP_PKT_REGISTER_REPLY ? (v ? 2 : 0) : (v ? 3 : 1), i;
				const char *ips[3] = {"10.0.0.1", "192.0.2.10", "198.51.100.7"};
				char *p;
				r->ucc_type = v ? GMTP_MEDIA_ADAPT_UCC : GMTP_DELAY_UCC;
				r->nrelays = (uint8_t)n;
				list = (struct gmtp_hdr_relay *)(var + sizeof(*r));
				for (i = 0; i < n; i++)
					relay_entry(&list[i], (uint8_t)(0x50 + i), ips[i]);
				varlen = sizeof(*r) + (size_t)n * sizeof(struct gmtp_hdr_relay);
				p = f.var + sprintf(f.var, "{\"ucc_type\": %d, \"nrelays\": %d, \"relays\": [",
						    v ? 1 : 0, n);
				for (i = 0; i < n; i++)
					p += sprintf(p, "%s{\"relay_id_seed\": %d, \"relay_ip\": \"%s\"}",
						     i ? ", " : "", 0x50 + i, ips[i]);
				sprintf(p, "]}");
				break;
			}
			case GMTP_PKT_RELAYQUERY_REPLY: {
				/* UDP profile: payload carries one gmtp_hdr_relay (spec 7.3) */
				struct gmtp_hdr_relay r;
				relay_entry(&r, (uint8_t)(0x60 + v), v ? "0.0.0.0" : "10.0.0.1");
				memcpy(payload, &r, sizeof(r));
				plen = sizeof(r);
				snprintf(f.var, sizeof(f.var),
					 "{\"payload_relay\": {\"relay_id_seed\": %d, \"relay_ip\": \"%s\"}}",
					 0x60 + v, v ? "0.0.0.0" : "10.0.0.1");
				if (v) {
					/* IPv6 relay: ADDR6 option, field 5 (RELAYQUERY_REPLY relay_ip) */
					uint8_t a6[16];
					inet_pton(AF_INET6, "2001:db8::1", a6);
					opts[0] = OPT_ADDR6; opts[1] = 20; opts[2] = 5; opts[3] = 0;
					memcpy(opts + 4, a6, 16);
					optlen = 20;
					optdesc = "ADDR6(field=5,index=0,2001:db8::1)";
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
				relay_entry(&d->relay, (uint8_t)(0x80 + v), v ? "203.0.113.9" : "10.0.0.1");
				d->relay_port = htons(v ? 65535 : 2000);
				varlen = sizeof(*d);
				snprintf(f.var, sizeof(f.var),
					 "{\"relay_id_seed\": %d, \"relay_ip\": \"%s\", \"relay_port\": %d}",
					 0x80 + v, v ? "203.0.113.9" : "10.0.0.1", v ? 65535 : 2000);
				break;
			}
			default:
				break; /* header-only types */
			}
			glen = build(pkt, &f, var, varlen, payload, plen);
			if (v && optlen == 0 && (type == GMTP_PKT_REQUEST || type == GMTP_PKT_REGISTER)) {
				/* client/relay upstream packet with PATH_TOKEN + TARGET (IPv4) */
				static const uint8_t tok[8] = {0xde, 0xad, 0xbe, 0xef, 0x01, 0x23, 0x45, 0x67};
				uint32_t a = ip4("192.0.2.1");
				opts[0] = OPT_PATH_TOKEN; opts[1] = 10; memcpy(opts + 2, tok, 8);
				opts[10] = OPT_TARGET; opts[11] = 10; opts[12] = 4; opts[13] = 0;
				opts[14] = 0xEF; opts[15] = 0x2E; /* UDP port 61230 */
				memcpy(opts + 16, &a, 4);
				optlen = 20;
				optdesc = "PATH_TOKEN(deadbeef01234567) TARGET(192.0.2.1 udp/61230)";
			}
			if (v && optlen == 0 && type == GMTP_PKT_DATA) {
				/* gateway output: ORIGIN(IPv4, proto 100, 10.0.0.2) */
				uint32_t a = ip4("10.0.0.2");
				opts[0] = OPT_ORIGIN; opts[1] = 8; opts[2] = 4; opts[3] = 100;
				memcpy(opts + 4, &a, 4);
				optlen = 8;
				optdesc = "ORIGIN(ipv4, proto 100, 10.0.0.2)";
			}
			snprintf(name, sizeof(name), "%s-%c", type_name[type], v ? 'b' : 'a');
			snprintf(desc, sizeof(desc), "%s, variant %c (%s)", type_name[type],
				 v ? 'b' : 'a', v ? "edge values, shim checksum on" : "typical values, shim checksum off");
			emit(name, desc, &f, pkt, glen, flags, opts, optlen, optdesc);
		}
	}

	/* shim-only control messages (K=1, Profile 0) */
	{
		/* keepalive, no response requested */
		opts[0] = OPT_KEEPALIVE; opts[1] = 10; opts[2] = 0; opts[3] = 0;
		opts[4] = 0x11; opts[5] = 0x22; opts[6] = 0x33; opts[7] = 0x44;
		opts[8] = 0; opts[9] = 0; opts[10] = OPT_PAD1; opts[11] = OPT_PAD1;
		emit("KEEPALIVE-a", "Shim-only NAT keepalive (kind 0), nonce 0x11223344", NULL, NULL, 0,
		     SHIM_F_K, opts, 12, "KEEPALIVE(kind=0,nonce=11223344) PAD1 PAD1");
		/* keepalive with path token, checksum on */
		opts[0] = OPT_KEEPALIVE; opts[1] = 10; opts[2] = 0; opts[3] = 0;
		opts[4] = 0xCA; opts[5] = 0xFE; opts[6] = 0xBA; opts[7] = 0xBE; opts[8] = 0; opts[9] = 0;
		opts[10] = OPT_PATH_TOKEN; opts[11] = 10;
		memcpy(opts + 12, "\xde\xad\xbe\xef\x01\x23\x45\x67", 8);
		emit("KEEPALIVE-b", "Shim-only NAT keepalive with PATH_TOKEN, checksum on", NULL, NULL, 0,
		     SHIM_F_K | SHIM_F_C, opts, 20,
		     "KEEPALIVE(kind=0,nonce=cafebabe) PATH_TOKEN(deadbeef01234567)");
		/* DPLPMTUD probe (kind 1): 20-byte shim + zero probe body = 1200-byte UDP payload */
		{
			uint8_t body[1200];
			uint8_t o[12] = {OPT_KEEPALIVE, 10, 1, 0, 0x00, 0x00, 0x04, 0xB0, 0x04, 0xB0,
					 OPT_PAD1, OPT_PAD1};
			memset(body, 0, sizeof(body));
			{
				uint8_t udp[1400];
				size_t ulen = encap(udp, SHIM_F_K | SHIM_F_C, PROFILE_NONE, o, 12,
						    body, 1200 - 20);
				printf(",\n    {\"name\": \"PROBE-a\", \"description\": \"DPLPMTUD probe (kind 1), nonce 0x000004b0, probed size 1200 (total UDP payload)\","
				       "\n     \"shim\": {\"flags\": \"KC\", \"profile\": 0, \"shim_len_words\": 5, \"options\": \"KEEPALIVE(kind=1,nonce=000004b0,size=1200) PAD1 PAD1\", \"probe_body_len\": 1180},"
				       "\n     \"udp_payload_hex\": ");
				hex(udp, ulen);
				printf("}");
			}
		}
		/* probe-ack */
		opts[0] = OPT_KEEPALIVE; opts[1] = 10; opts[2] = 2; opts[3] = 0;
		opts[4] = 0x00; opts[5] = 0x00; opts[6] = 0x04; opts[7] = 0xB0; opts[8] = 0x04; opts[9] = 0xB0;
		opts[10] = OPT_PAD1; opts[11] = OPT_PAD1;
		emit("PROBE_ACK-a", "Probe acknowledgement (kind 2) echoing nonce and size 1200", NULL,
		     NULL, 0, SHIM_F_K | SHIM_F_C, opts, 12,
		     "KEEPALIVE(kind=2,nonce=000004b0,size=1200) PAD1 PAD1");
		/* cookie challenge echo (address validation) */
		opts[0] = OPT_KEEPALIVE; opts[1] = 10; opts[2] = 0; opts[3] = 0;
		opts[4] = 0x01; opts[5] = 0x02; opts[6] = 0x03; opts[7] = 0x04; opts[8] = 0; opts[9] = 0;
		opts[10] = OPT_COOKIE; opts[11] = 10;
		memcpy(opts + 12, "\x8b\xad\xf0\x0d\x5e\xed\x00\x01", 8);
		emit("COOKIE_ECHO-a", "Keepalive echoing an address-validation COOKIE", NULL, NULL, 0,
		     SHIM_F_K | SHIM_F_C, opts, 20,
		     "KEEPALIVE(kind=0,nonce=01020304) COOKIE(8badf00d5eed0001)");
	}

	printf("\n  ]\n}\n");
	return 0;
}
