/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gmtp_wire.h - portable reference codec for the GMTP header (issue #67).
 *
 * This is the wire format the Linux kernel GMTP emits today ("legacy Linux
 * wire", see tests/vectors/README.md): struct gmtp_hdr from
 * include/uapi/linux/gmtp.h as laid out by GCC on little-endian x86_64,
 * with seq, transm_r and the time stamps in host (little-endian) order and
 * the ports in network order. The codec reads and writes bytes explicitly,
 * so it gives the same result on every compiler, word size and byte order,
 * which the kernel structs do not.
 *
 * It lives under tests/ until the shared core is extracted (#60 layout,
 * #61 extraction); then it moves to core/ unchanged and the tests follow.
 * The UDP specification (#62) may define a new, explicitly specified wire
 * format; this codec then remains the reference for the legacy one.
 *
 * C99, no allocation, no OS calls: usable in kernels and RTOS images.
 */
#ifndef GMTP_WIRE_H
#define GMTP_WIRE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GMTP_WIRE_FIXED_LEN	36
#define GMTP_WIRE_MAX_HDR_LEN	2047	/* 11-bit hdrlen */
#define GMTP_WIRE_FLOWNAME_LEN	16
#define GMTP_WIRE_RELAY_ID_LEN	16
#define GMTP_WIRE_RELAY_LEN	20	/* struct gmtp_hdr_relay */
#define GMTP_WIRE_MAX_RELAYS	69	/* GMTP_MAX_RELAY_NUM */

/* IP protocol numbers (#59). */
#define GMTP_WIRE_IPPROTO_IANA		100
#define GMTP_WIRE_IPPROTO_EXPERIMENTAL	254

enum gmtp_wire_type {
	GMTP_WIRE_REQUEST = 0,
	GMTP_WIRE_REQUESTNOTIFY,
	GMTP_WIRE_RESPONSE,
	GMTP_WIRE_REGISTER,
	GMTP_WIRE_REGISTER_REPLY,
	GMTP_WIRE_ROUTE_NOTIFY,
	GMTP_WIRE_RELAYQUERY,
	GMTP_WIRE_RELAYQUERY_REPLY,
	GMTP_WIRE_DATA,
	GMTP_WIRE_ACK,
	GMTP_WIRE_DATAACK,
	GMTP_WIRE_MEDIADESC,
	GMTP_WIRE_DATAPULL_REQUEST,
	GMTP_WIRE_DATAPULL_RESPONSE,
	GMTP_WIRE_ELECT_REQUEST,
	GMTP_WIRE_ELECT_RESPONSE,
	GMTP_WIRE_CLOSE,
	GMTP_WIRE_RESET,
	GMTP_WIRE_FEEDBACK,
	GMTP_WIRE_DELEGATE,
	GMTP_WIRE_DELEGATE_REPLY,
	GMTP_WIRE_INVALID	/* first invalid type, GMTP_PKT_INVALID */
};

/* Result of gmtp_wire_parse(): the reasons gmtp_check_packet() drops. */
enum gmtp_wire_err {
	GMTP_WIRE_OK = 0,
	GMTP_WIRE_ESHORT,	/* fewer than 36 bytes */
	GMTP_WIRE_ETYPE,	/* type >= GMTP_WIRE_INVALID */
	GMTP_WIRE_EHDRLEN,	/* hdrlen < minimum for type, or > packet */
	GMTP_WIRE_ENRELAYS,	/* nrelays > 69 */
	GMTP_WIRE_ERELAYLEN,	/* hdrlen too small for nrelays */
	GMTP_WIRE_EBUF		/* output buffer too small (build only) */
};

struct gmtp_wire_relay {
	uint8_t id[GMTP_WIRE_RELAY_ID_LEN];
	uint8_t ip[4];		/* network order, opaque */
};

struct gmtp_wire_hdr {
	uint8_t version;	/* 2 bits */
	uint8_t type;		/* 5 bits */
	uint16_t hdrlen;	/* 11 bits, bytes */
	uint16_t server_rtt;	/* 12 bits */
	uint8_t pull;		/* 1 bit */
	uint8_t relay;		/* 1 bit */
	uint16_t sport;		/* host value (network order on the wire) */
	uint16_t dport;
	uint32_t seq;		/* host value (little-endian on the wire) */
	uint32_t transm_r;
	uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN];
};

/* Variable part, by type. Only the member for hdr.type is meaningful. */
struct gmtp_wire_pkt {
	struct gmtp_wire_hdr hdr;
	union {
		struct { uint32_t tstamp; } data;
		struct { uint32_t orig_tstamp; } ack;
		struct { uint32_t tstamp, orig_tstamp; } dataack;
		struct { uint32_t orig_tstamp; uint8_t nclients; } feedback;
		struct { uint8_t code; uint8_t data[3]; } reset;
		struct { uint8_t relay_id[GMTP_WIRE_RELAY_ID_LEN]; } reg;
		struct { uint8_t ucc_type; uint8_t nrelays; } route; /* REGISTER_REPLY, ROUTE_NOTIFY */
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
	} v;
	/* REGISTER_REPLY and ROUTE_NOTIFY relay list (v.route.nrelays). */
	struct gmtp_wire_relay relays[GMTP_WIRE_MAX_RELAYS];
	/* Set by parse: payload position in the input buffer. */
	size_t payload_off;
	size_t payload_len;
};

/* Size of the variable header for a type (gmtp_packet_hdr_variable_len). */
unsigned int gmtp_wire_varlen(unsigned int type);

/* Minimum header length for a type: 36 + varlen. */
unsigned int gmtp_wire_min_hdrlen(unsigned int type);

/* Header length a packet needs: min_hdrlen + nrelays * 20 when relevant. */
unsigned int gmtp_wire_needed_hdrlen(const struct gmtp_wire_pkt *p);

/*
 * Parse and validate one GMTP packet (header and payload, without the IP
 * header). Same acceptance rules as the kernel's gmtp_check_packet(),
 * except the PACKET_HOST destination rule, which needs the link layer.
 */
enum gmtp_wire_err gmtp_wire_parse(const uint8_t *buf, size_t len,
				   struct gmtp_wire_pkt *out);

/*
 * Write the header (p->hdr.hdrlen bytes, padding zeroed, as the kernel's
 * gmtp_zeroed_hdr() does) into buf. Returns the number of bytes written,
 * or 0 if cap is too small or hdrlen is below gmtp_wire_needed_hdrlen().
 */
size_t gmtp_wire_build(const struct gmtp_wire_pkt *p, uint8_t *buf, size_t cap);

const char *gmtp_wire_type_name(unsigned int type);
const char *gmtp_wire_strerror(enum gmtp_wire_err err);

/* RFC 1071 Internet checksum of len bytes (folded, complemented). */
uint16_t gmtp_wire_inet_csum(const uint8_t *buf, size_t len);

/*
 * Rewrite the protocol byte of an IPv4 header (ihl * 4 bytes) and fix its
 * checksum: used by raw-IP ports and by the 254 -> 100 vector tests.
 * Returns 0, or -1 when the buffer is not an IPv4 header.
 */
int gmtp_wire_ipv4_set_proto(uint8_t *iph, size_t len, uint8_t proto);

#ifdef __cplusplus
}
#endif

#endif /* GMTP_WIRE_H */
