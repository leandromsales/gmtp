/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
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
#include "gmtp/addr.h"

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
#define GMTP_UDP_OPT_CC           0x85u  /* CCID negotiation, Section 8.4 */

#define GMTP_UDP_KA_KEEPALIVE     0u
#define GMTP_UDP_KA_PROBE         1u
#define GMTP_UDP_KA_PROBE_ACK     2u

#define GMTP_UDP_MAX_OPTIONS      64
#define GMTP_UDP_MAX_HANDLES      32
#define GMTP_UDP_MAX_ADDR6        50  /* shim holds at most 50 ADDR6 options */

/* ADDR6 field ids (docs/spec/gmtp-over-udp.md section 10.2). */
#define GMTP_UDP_ADDR6_FID_DELEGATE 1
#define GMTP_UDP_ADDR6_FID_MCST     2
#define GMTP_UDP_ADDR6_FID_RELAY    4
#define GMTP_UDP_ADDR6_FID_QUERY    5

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


/* Pad an option buffer to a multiple of 4 with PAD1 / PADN. Returns new length, or 0. */
size_t gmtp_udp_opt_pad(uint8_t *opts, size_t len, size_t cap);

/* Append a well-formed option; returns new length, or 0 on error. */
size_t gmtp_udp_opt_append_addr6(uint8_t *opts, size_t len, size_t cap,
				 uint8_t field_id, uint8_t index,
				 const uint8_t ip[16]);
size_t gmtp_udp_opt_append_target(uint8_t *opts, size_t len, size_t cap,
				  const struct gmtp_hal_addr *addr, uint16_t udp_port);
size_t gmtp_udp_opt_append_origin(uint8_t *opts, size_t len, size_t cap,
				  const struct gmtp_hal_addr *addr, uint8_t ipproto);

/*
 * Resolved Profile 1 and shim addresses after applying ADDR6, TARGET and
 * ORIGIN (IPv4 fields are used when no ADDR6 is present).
 */
struct gmtp_udp_addrs {
	struct gmtp_hal_addr delegate;
	uint8_t has_delegate;
	struct gmtp_hal_addr mcst;
	uint8_t has_mcst;
	struct gmtp_hal_addr relays[GMTP_WIRE_MAX_RELAYS];
	uint8_t nrelays;
	struct gmtp_hal_addr query_relay;
	uint8_t has_query_relay;
	struct gmtp_hal_addr target;
	uint16_t target_udp_port;
	uint8_t has_target;
	struct gmtp_hal_addr origin;
	uint8_t origin_proto;
	uint8_t has_origin;
};

int gmtp_udp_collect_addrs(const struct gmtp_udp_pkt *pkt,
			   const uint8_t *inner_raw, size_t inner_raw_len,
			   struct gmtp_udp_addrs *out);

/* GMTP-UDP unicast 6-tuple (spec section 6.4). Addresses are canonical. */
struct gmtp_udp_flow_key {
	struct gmtp_hal_addr remote;
	struct gmtp_hal_addr local;
	uint16_t remote_udp;
	uint16_t local_udp;
	uint16_t remote_gmtp;
	uint16_t local_gmtp;
};

void gmtp_udp_flow_key_init(struct gmtp_udp_flow_key *k,
			    const struct gmtp_hal_addr *remote, uint16_t remote_udp,
			    uint16_t remote_gmtp,
			    const struct gmtp_hal_addr *local, uint16_t local_udp,
			    uint16_t local_gmtp);
int gmtp_udp_flow_key_eq(const struct gmtp_udp_flow_key *a,
			 const struct gmtp_udp_flow_key *b);
uint32_t gmtp_udp_flow_key_hash(const struct gmtp_udp_flow_key *k);

/* Multicast channel match key: <flowname, group, UDP destination port>. */
struct gmtp_udp_mcast_key {
	uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN];
	struct gmtp_hal_addr group;
	uint16_t udp_port;
};

void gmtp_udp_mcast_key_init(struct gmtp_udp_mcast_key *k,
			     const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN],
			     const struct gmtp_hal_addr *group, uint16_t udp_port);
int gmtp_udp_mcast_key_eq(const struct gmtp_udp_mcast_key *a,
			  const struct gmtp_udp_mcast_key *b);
uint32_t gmtp_udp_mcast_key_hash(const struct gmtp_udp_mcast_key *k);

/* Fill a handle from a dual-stack UDP endpoint (v4-mapped is unmapped). */
void gmtp_udp_handle_set(struct gmtp_udp_handle *h, uint16_t handle,
			 uint16_t gmtp_port, uint16_t udp_port,
			 const struct gmtp_hal_addr *addr, uint8_t from_client);

const struct gmtp_udp_handle *gmtp_udp_handle_lookup(const struct gmtp_udp_handle *handles,
						     size_t nhandles, uint16_t handle,
						     const struct gmtp_hal_addr *src,
						     uint16_t src_udp, uint16_t src_gmtp);

/*
 * Channel / handle table used by relays (IPv4 and IPv6 keys).
 * Storage is provided by the caller so transport/udp stays allocation-free.
 */
struct gmtp_udp_channel_table {
	struct gmtp_udp_handle *handles;
	uint32_t cap;
	uint32_t n;
};

int gmtp_udp_channel_table_init(struct gmtp_udp_channel_table *t,
				struct gmtp_udp_handle *storage, uint32_t cap);
void gmtp_udp_channel_table_destroy(struct gmtp_udp_channel_table *t);
struct gmtp_udp_handle *gmtp_udp_channel_add(struct gmtp_udp_channel_table *t,
					     uint16_t handle, uint16_t gmtp_port,
					     uint16_t udp_port,
					     const struct gmtp_hal_addr *addr,
					     uint8_t from_client);
const struct gmtp_udp_handle *gmtp_udp_channel_lookup(const struct gmtp_udp_channel_table *t,
						      uint16_t handle,
						      const struct gmtp_hal_addr *src,
						      uint16_t src_udp, uint16_t src_gmtp);
int gmtp_udp_channel_remove(struct gmtp_udp_channel_table *t, uint16_t handle,
			    const struct gmtp_hal_addr *src, uint16_t src_udp,
			    uint16_t src_gmtp);

#ifdef __cplusplus
}
#endif

#endif /* GMTP_UDP_H */
