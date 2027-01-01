/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * addr.h - family-agnostic IPv4/IPv6 helpers for the portable core (#63).
 *
 * Addresses are stored as struct gmtp_hal_addr (16-octet, network order,
 * optional IPv6 scope_id) as required by ADR-0001 section 11 and
 * docs/spec/gmtp-over-udp.md section 10.1. IPv4-mapped IPv6 addresses
 * (::ffff:a.b.c.d) are converted to IPv4 before comparison, hashing, or
 * writing an IPv4 field.
 */
#ifndef GMTP_ADDR_H
#define GMTP_ADDR_H

#include "gmtp_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GMTP_ADDR_V4_LEN 4
#define GMTP_ADDR_V6_LEN 16

/* IPv4 organization-local multicast, RFC 2365 section 6.2: 239.192.0.0/14. */
#define GMTP_MCAST_V4_PREFIX_A 239
#define GMTP_MCAST_V4_PREFIX_B 192
#define GMTP_MCAST_V4_MASK_B   0xfcu  /* /14 starts in the second octet */

/* IPv6 organization-local transient, RFC 4291 section 2.7: ff18::/16 (T=1, scope 8). */
#define GMTP_MCAST_V6_FLAGS_SCOPE 0x18u
/* RFC 3306 unicast-prefix-based groups with the same scope: ff38::/16. */
#define GMTP_MCAST_V6_FLAGS_SCOPE_P 0x38u

void gmtp_addr_clear(struct gmtp_hal_addr *a);
void gmtp_addr_copy(struct gmtp_hal_addr *dst, const struct gmtp_hal_addr *src);

/* bytes are in network order. ipv4 uses bytes[0..3]. */
void gmtp_addr_set_ipv4(struct gmtp_hal_addr *a, const uint8_t ip[4]);
void gmtp_addr_set_ipv4_octets(struct gmtp_hal_addr *a,
			       uint8_t a0, uint8_t a1, uint8_t a2, uint8_t a3);
void gmtp_addr_set_ipv6(struct gmtp_hal_addr *a, const uint8_t ip[16],
			uint32_t scope_id);

/* 1 if a is ::ffff:a.b.c.d. */
int gmtp_addr_is_v4mapped(const struct gmtp_hal_addr *a);

/* Convert a v4-mapped IPv6 address to IPv4 in place. Returns 1 if converted. */
int gmtp_addr_unmap_v4mapped(struct gmtp_hal_addr *a);

/* Copy and unmap. */
void gmtp_addr_canonical(struct gmtp_hal_addr *dst, const struct gmtp_hal_addr *src);

int gmtp_addr_is_unspecified(const struct gmtp_hal_addr *a);
int gmtp_addr_is_loopback(const struct gmtp_hal_addr *a);
int gmtp_addr_is_multicast(const struct gmtp_hal_addr *a);

/* IPv4 239.192.0.0/14, or IPv6 ff18::/16 / ff38::/16. */
int gmtp_addr_is_org_local_mcast(const struct gmtp_hal_addr *a);

/* IPv6 multicast scope (low nibble of byte 1), or 0 when not IPv6 multicast. */
uint8_t gmtp_addr_ipv6_scope(const struct gmtp_hal_addr *a);

/*
 * Equality after canonicalisation: a v4-mapped address equals the matching
 * IPv4 address. IPv6 compares scope_id as well.
 */
int gmtp_addr_eq(const struct gmtp_hal_addr *a, const struct gmtp_hal_addr *b);

/* FNV-1a of the canonical family, address bytes and IPv6 scope_id (BE). */
uint32_t gmtp_addr_hash(const struct gmtp_hal_addr *a);

/*
 * Write the 4-octet IPv4 form of a (IPv4 or v4-mapped). Returns 0, or
 * GMTP_EINVAL when a is a real IPv6 address (the caller must use ADDR6
 * and write 0.0.0.0 in the Profile 1 field).
 */
int gmtp_addr_to_ipv4_field(const struct gmtp_hal_addr *a, uint8_t ip[4]);

/*
 * Derive an organization-local multicast group from key (typically a
 * flowname). family is GMTP_HAL_AF_INET4 or GMTP_HAL_AF_INET6.
 */
void gmtp_addr_make_org_mcast(struct gmtp_hal_addr *a, uint8_t family,
			      const uint8_t *key, size_t key_len);

/*
 * UDP checksum of a UDP header and payload (RFC 768 / RFC 8200 section 8.1).
 * The checksum field of *udp is ignored (treated as zero). src and dst must
 * have the same family after v4-mapped unmapping. Returns the value to
 * store in the UDP checksum field (never 0: 0x0000 is sent as 0xFFFF).
 * Returns 0 on a bad argument (the value a sender must not put on the wire
 * as a computed checksum).
 */
uint16_t gmtp_addr_udp_checksum(const struct gmtp_hal_addr *src,
				const struct gmtp_hal_addr *dst,
				const uint8_t *udp, size_t udp_len);

/* 1 when the UDP checksum field matches and is not zero. */
int gmtp_addr_udp_checksum_ok(const struct gmtp_hal_addr *src,
			      const struct gmtp_hal_addr *dst,
			      const uint8_t *udp, size_t udp_len);

#ifdef __cplusplus
}
#endif

#endif /* GMTP_ADDR_H */
