/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gmtp_udp.h - GMTP-over-UDP Profile 1 shim (docs/spec/gmtp-over-udp.md,
 * issue #62, extracted as the portable framing of #61).
 *
 * OS-free, same hygiene rules as core/. Uses the core Profile 1 codec for
 * the inner packet.
 */
#ifndef GMTP_UDP_H
#define GMTP_UDP_H

#include "gmtp_hal.h"
#include "gmtp/wire.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GMTP_UDP_MAGIC0           0x0Eu
#define GMTP_UDP_MAGIC1           0x47u
#define GMTP_UDP_SVER             1u
#define GMTP_UDP_SHIM_MIN         8u
#define GMTP_UDP_PROFILE_NONE     0u
#define GMTP_UDP_PROFILE_1        1u

#define GMTP_UDP_OPT_PAD1         0x00u
#define GMTP_UDP_OPT_PADN         0x01u
#define GMTP_UDP_OPT_KEEPALIVE    0x02u
#define GMTP_UDP_OPT_PATH_TOKEN   0x03u
#define GMTP_UDP_OPT_TARGET       0x04u
#define GMTP_UDP_OPT_ADDR6        0x05u
#define GMTP_UDP_OPT_COOKIE       0x06u
#define GMTP_UDP_OPT_CHANNEL      0x07u
#define GMTP_UDP_OPT_UNICAST      0x08u
#define GMTP_UDP_OPT_ORIGIN       0x84u

#define GMTP_UDP_KA_KEEPALIVE     0u
#define GMTP_UDP_KA_PROBE         1u
#define GMTP_UDP_KA_PROBE_ACK     2u

#define GMTP_UDP_MAX_OPTIONS      64
#define GMTP_UDP_MAX_HANDLES      32

/* Default endpoint: types 2, 11, 12, 13 are unimplemented (rule P7). */
#define GMTP_UDP_UNIMPL_DEFAULT \
	((1u << GMTP_WIRE_RESPONSE) | (1u << GMTP_WIRE_MEDIADESC) | \
	 (1u << GMTP_WIRE_DATAPULL_REQUEST) | (1u << GMTP_WIRE_DATAPULL_RESPONSE))

enum gmtp_udp_rule {
	GMTP_UDP_OK = 0,
	GMTP_UDP_S1, GMTP_UDP_S2, GMTP_UDP_S3, GMTP_UDP_S4, GMTP_UDP_S5,
	GMTP_UDP_S6, GMTP_UDP_S7, GMTP_UDP_S8, GMTP_UDP_S9, GMTP_UDP_S10,
	GMTP_UDP_O1, GMTP_UDP_O2, GMTP_UDP_O3, GMTP_UDP_O4,
	GMTP_UDP_O5, GMTP_UDP_O6, GMTP_UDP_O7,
	GMTP_UDP_P1, GMTP_UDP_P2, GMTP_UDP_P3, GMTP_UDP_P4,
	GMTP_UDP_P5, GMTP_UDP_P6, GMTP_UDP_P7,
	GMTP_UDP_A1,
	GMTP_UDP_R1,
	GMTP_UDP_B1
};

enum gmtp_udp_role {
	GMTP_UDP_ROLE_NONE = 0,
	GMTP_UDP_ROLE_CLIENT,
	GMTP_UDP_ROLE_RELAY,
	GMTP_UDP_ROLE_REPORTER
};

struct gmtp_udp_opt {
	uint8_t type;
	uint8_t length;      /* 1 for PAD1, else Type+Length inclusive */
	const uint8_t *val;  /* bytes after Type (PAD1) or Type+Length */
	uint8_t val_len;
};

struct gmtp_udp_handle {
	uint16_t handle;     /* CHANNEL handle, host order */
	uint16_t gmtp_port;  /* owner's GMTP port */
	uint16_t udp_port;
	uint8_t family;      /* 4 or 6 */
	uint8_t from_client; /* 1 if this is a client handle (sport towards relay) */
	uint8_t udp_addr[16];
};

struct gmtp_udp_rx_ctx {
	enum gmtp_udp_role role;
	uint32_t unimplemented; /* bitmask of inner types, 0 = use default */
	const struct gmtp_udp_handle *handles;
	size_t nhandles;
	uint16_t reporter_port;
	uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN];
	uint8_t has_flowname;
	uint8_t has_src;
	uint16_t src_gmtp_port; /* inner sport as received, for R1 */
	uint16_t src_udp_port;
	uint8_t src_family;
	uint8_t src_udp_addr[16];
	uint8_t from_known_relay; /* reporter bootstrap: sender is this reporter's relay */
	uint8_t has_connection;   /* reporter has a matching live entry */
};

struct gmtp_udp_shim {
	uint8_t sver;
	uint8_t k;
	uint8_t c;
	uint8_t shim_len_words;
	uint8_t profile;
	uint16_t checksum; /* host value of the on-wire big-endian field */
	size_t shim_len;
	size_t inner_off;
	size_t inner_len;
	struct gmtp_udp_opt opts[GMTP_UDP_MAX_OPTIONS];
	unsigned int nopts;
};

struct gmtp_udp_pkt {
	struct gmtp_udp_shim shim;
	struct gmtp_wire_pkt inner;
	int has_inner;
};

const char *gmtp_udp_rule_name(enum gmtp_udp_rule rule);

/* Compute the Shim Checksum over payload (checksum field is ignored). */
uint16_t gmtp_udp_shim_checksum(const uint8_t *payload, size_t len);

/*
 * Write a Profile 1 shim in front of an already-built inner packet (or a
 * K=1 control message with no inner). opts/opts_len is the already padded
 * options area (multiple of 4, may be NULL/0). Returns total length, or 0
 * on error.
 */
size_t gmtp_udp_build(uint8_t k, uint8_t profile,
		      const uint8_t *opts, size_t opts_len,
		      const uint8_t *inner, size_t inner_len,
		      uint8_t *out, size_t cap);

/*
 * Receive procedure of spec section 4.4. ctx may be NULL (stateless
 * default endpoint). On GMTP_UDP_OK, *out is filled.
 */
enum gmtp_udp_rule gmtp_udp_receive(const uint8_t *payload, size_t len,
				    const struct gmtp_udp_rx_ctx *ctx,
				    struct gmtp_udp_pkt *out);

#ifdef __cplusplus
}
#endif

#endif /* GMTP_UDP_H */
