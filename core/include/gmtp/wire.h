/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * wire.h - portable GMTP Profile 1 wire codec (issue #61, ADR-0001 §11).
 *
 * Explicit 36-octet layout, no bitfields and no packed structs. The bytes
 * match the Linux kernel GMTP on every compiler and endianness (golden
 * vectors in tests/vectors and tests/vectors/gmtp-over-udp/).
 *
 * MEDIADESC (11), DATAPULL_* (12, 13) and RELAYQUERY_* (6, 7) are recognised
 * as type values with no variable sub-header. Their layouts stay undefined
 * until issue #23 is decided; default endpoints treat types 2, 11, 12 and 13
 * as unimplemented (GMTP-over-UDP rule P7).
 */
#ifndef GMTP_WIRE_H
#define GMTP_WIRE_H

#include "gmtp_hal.h"
#include "gmtp/proto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GMTP_WIRE_FIXED_LEN     36
#define GMTP_WIRE_MAX_HDR_LEN   2047  /* 11-bit hdrlen */
#define GMTP_WIRE_FLOWNAME_LEN  16
#define GMTP_WIRE_RELAY_ID_LEN  16
#define GMTP_WIRE_RELAY_LEN     20    /* id[16] + ipv4[4] */
#define GMTP_WIRE_MAX_RELAYS    69    /* GMTP_MAX_RELAY_NUM */
#define GMTP_WIRE_VERSION       1
#define GMTP_WIRE_CC_VAR_LEN    4   /* struct gmtp_hdr_cc */
/* Profile 1 over UDP: types above this are discarded (P3). The native
 * sentinel GMTP_WIRE_INVALID is 22 and must not be used for this test. */
#define GMTP_UDP_MAX_TYPE       20

/* Historical aliases used by the #67 tests. */
#define GMTP_WIRE_IPPROTO_IANA         GMTP_IPPROTO_IANA
#define GMTP_WIRE_IPPROTO_EXPERIMENTAL GMTP_IPPROTO_EXPERIMENTAL

enum gmtp_wire_type {
	GMTP_WIRE_REQUEST = 0,
	GMTP_WIRE_REQUESTNOTIFY,
	GMTP_WIRE_RESPONSE,           /* #23: not implemented today */
	GMTP_WIRE_REGISTER,
	GMTP_WIRE_REGISTER_REPLY,
	GMTP_WIRE_ROUTE_NOTIFY,
	GMTP_WIRE_RELAYQUERY,         /* #23: not implemented today */
	GMTP_WIRE_RELAYQUERY_REPLY,   /* #23: not implemented today */
	GMTP_WIRE_DATA,
	GMTP_WIRE_ACK,
	GMTP_WIRE_DATAACK,
	GMTP_WIRE_MEDIADESC,          /* #23: not implemented today */
	GMTP_WIRE_DATAPULL_REQUEST,   /* #23: not implemented today */
	GMTP_WIRE_DATAPULL_RESPONSE,  /* #23: not implemented today */
	GMTP_WIRE_ELECT_REQUEST,
	GMTP_WIRE_ELECT_RESPONSE,
	GMTP_WIRE_CLOSE,
	GMTP_WIRE_RESET,
	GMTP_WIRE_FEEDBACK,
	GMTP_WIRE_DELEGATE,
	GMTP_WIRE_DELEGATE_REPLY,
	GMTP_WIRE_CC,                 /* 21: congestion-control negotiation */
	GMTP_WIRE_INVALID             /* 22 */
};

enum gmtp_wire_err {
	GMTP_WIRE_OK = 0,
	GMTP_WIRE_ESHORT,
	GMTP_WIRE_ETYPE,
	GMTP_WIRE_EHDRLEN,
	GMTP_WIRE_ENRELAYS,
	GMTP_WIRE_ERELAYLEN,
	GMTP_WIRE_EBUF
};

struct gmtp_wire_relay {
	uint8_t id[GMTP_WIRE_RELAY_ID_LEN];
	uint8_t ip[4]; /* network order, opaque */
};

struct gmtp_wire_hdr {
	uint8_t version;       /* 2 bits */
	uint8_t type;          /* 5 bits */
	uint16_t hdrlen;       /* 11 bits, bytes */
	uint16_t server_rtt;   /* 12 bits */
	uint8_t pull;          /* 1 bit */
	uint8_t relay;         /* 1 bit */
	uint16_t sport;        /* host value (network order on the wire) */
	uint16_t dport;
	uint32_t seq;          /* host value (little-endian on the wire) */
	uint32_t transm_r;
	uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN];
};

struct gmtp_wire_pkt {
	struct gmtp_wire_hdr hdr;
	union {
		struct { uint32_t tstamp; } data;
		struct { uint32_t orig_tstamp; } ack;
		struct { uint32_t tstamp, orig_tstamp; } dataack;
		struct { uint32_t orig_tstamp; uint8_t nclients; } feedback;
		struct { uint8_t code; uint8_t data[3]; } reset;
		struct { uint8_t relay_id[GMTP_WIRE_RELAY_ID_LEN]; } reg;
		struct { uint8_t ucc_type; uint8_t nrelays; } route;
		struct {
			uint8_t rn_code;
			uint8_t mcst_addr[4];
			uint16_t mcst_port;
			uint8_t relay_id[GMTP_WIRE_RELAY_ID_LEN];
			uint8_t reporter_addr[4];
			uint16_t reporter_port;
			uint8_t max_nclients;
		} reqnotify;
		struct {
			uint8_t relay_id[GMTP_WIRE_RELAY_ID_LEN];
			uint8_t max_nclients;
		} elect_req;
		struct { uint8_t code; } elect_resp;
		struct { struct gmtp_wire_relay relay; uint16_t port; } delegate;
		struct { uint8_t version; uint8_t reserved; uint16_t elem_len; } cc;
	} v;
	uint8_t ext[128];
	size_t ext_len;
	struct gmtp_wire_relay relays[GMTP_WIRE_MAX_RELAYS];
	size_t payload_off;
	size_t payload_len;
};

unsigned int gmtp_wire_varlen(unsigned int type);
unsigned int gmtp_wire_min_hdrlen(unsigned int type);
unsigned int gmtp_wire_needed_hdrlen(const struct gmtp_wire_pkt *p);

enum gmtp_wire_err gmtp_wire_parse(const uint8_t *buf, size_t len,
				   struct gmtp_wire_pkt *out);
size_t gmtp_wire_build(const struct gmtp_wire_pkt *p, uint8_t *buf, size_t cap);

const char *gmtp_wire_type_name(unsigned int type);
const char *gmtp_wire_strerror(enum gmtp_wire_err err);

/* RFC 1071 Internet checksum (folded, complemented). */
uint16_t gmtp_wire_inet_csum(const uint8_t *buf, size_t len);

/* One's-complement sum, folded to 16 bits, not complemented (for incremental updates). */
uint16_t gmtp_wire_inet_sum(const uint8_t *buf, size_t len);

/* True when every Profile 1 fixed-header padding bit is 0 (rule P4). */
int gmtp_wire_fixed_padding_ok(const uint8_t *buf, size_t len);

/*
 * Rewrite the protocol byte of an IPv4 header and fix its checksum.
 * Returns 0, or -1 when the buffer is not an IPv4 header.
 */
int gmtp_wire_ipv4_set_proto(uint8_t *iph, size_t len, uint8_t proto);

/*
 * Set the Next Header of a bare 40-octet IPv6 header (no extension
 * headers are walked). IPv6 has no header checksum. Returns 0, or -1
 * when the buffer is not a bare IPv6 header.
 */
int gmtp_wire_ipv6_set_nexthdr(uint8_t *ip6, size_t len, uint8_t nexthdr);

#ifdef __cplusplus
}
#endif

#endif /* GMTP_WIRE_H */
