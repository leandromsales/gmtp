/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
#include "gmtp/addr.h"
#include "gmtp/hash.h"
#include "gmtp/proto.h"
#include "gmtp/wire.h"

void gmtp_addr_clear(struct gmtp_hal_addr *a)
{
	if (a)
		gmtp_hal_memset(a, 0, sizeof(*a));
}

void gmtp_addr_copy(struct gmtp_hal_addr *dst, const struct gmtp_hal_addr *src)
{
	if (dst && src)
		gmtp_hal_memcpy(dst, src, sizeof(*dst));
}

void gmtp_addr_set_ipv4(struct gmtp_hal_addr *a, const uint8_t ip[4])
{
	gmtp_addr_clear(a);
	if (!a || !ip)
		return;
	a->family = GMTP_HAL_AF_INET4;
	gmtp_hal_memcpy(a->bytes, ip, 4);
}

void gmtp_addr_set_ipv4_octets(struct gmtp_hal_addr *a,
			       uint8_t a0, uint8_t a1, uint8_t a2, uint8_t a3)
{
	uint8_t ip[4];

	ip[0] = a0;
	ip[1] = a1;
	ip[2] = a2;
	ip[3] = a3;
	gmtp_addr_set_ipv4(a, ip);
}

void gmtp_addr_set_ipv6(struct gmtp_hal_addr *a, const uint8_t ip[16],
			uint32_t scope_id)
{
	gmtp_addr_clear(a);
	if (!a || !ip)
		return;
	a->family = GMTP_HAL_AF_INET6;
	a->scope_id = scope_id;
	gmtp_hal_memcpy(a->bytes, ip, 16);
}

int gmtp_addr_is_v4mapped(const struct gmtp_hal_addr *a)
{
	unsigned int i;

	if (!a || a->family != GMTP_HAL_AF_INET6)
		return 0;
	for (i = 0; i < 10; i++)
		if (a->bytes[i] != 0)
			return 0;
	return a->bytes[10] == 0xffu && a->bytes[11] == 0xffu;
}

int gmtp_addr_unmap_v4mapped(struct gmtp_hal_addr *a)
{
	uint8_t ip[4];

	if (!gmtp_addr_is_v4mapped(a))
		return 0;
	gmtp_hal_memcpy(ip, a->bytes + 12, 4);
	gmtp_addr_set_ipv4(a, ip);
	return 1;
}

void gmtp_addr_canonical(struct gmtp_hal_addr *dst, const struct gmtp_hal_addr *src)
{
	gmtp_addr_copy(dst, src);
	gmtp_addr_unmap_v4mapped(dst);
}

static int ipv4_zero(const uint8_t *b)
{
	return b[0] == 0 && b[1] == 0 && b[2] == 0 && b[3] == 0;
}

int gmtp_addr_is_unspecified(const struct gmtp_hal_addr *a)
{
	unsigned int i;

	if (!a || a->family == GMTP_HAL_AF_UNSPEC)
		return 1;
	if (a->family == GMTP_HAL_AF_INET4)
		return ipv4_zero(a->bytes);
	if (a->family == GMTP_HAL_AF_INET6) {
		for (i = 0; i < 16; i++)
			if (a->bytes[i] != 0)
				return 0;
		return 1;
	}
	return 0;
}

int gmtp_addr_is_loopback(const struct gmtp_hal_addr *a)
{
	struct gmtp_hal_addr c;
	unsigned int i;

	if (!a)
		return 0;
	gmtp_addr_canonical(&c, a);
	if (c.family == GMTP_HAL_AF_INET4)
		return c.bytes[0] == 127;
	if (c.family == GMTP_HAL_AF_INET6) {
		for (i = 0; i < 15; i++)
			if (c.bytes[i] != 0)
				return 0;
		return c.bytes[15] == 1;
	}
	return 0;
}

int gmtp_addr_is_multicast(const struct gmtp_hal_addr *a)
{
	struct gmtp_hal_addr c;

	if (!a)
		return 0;
	gmtp_addr_canonical(&c, a);
	if (c.family == GMTP_HAL_AF_INET4)
		return (c.bytes[0] & 0xf0u) == 0xe0u;
	if (c.family == GMTP_HAL_AF_INET6)
		return c.bytes[0] == 0xffu;
	return 0;
}

int gmtp_addr_is_org_local_mcast(const struct gmtp_hal_addr *a)
{
	struct gmtp_hal_addr c;

	if (!a)
		return 0;
	gmtp_addr_canonical(&c, a);
	if (c.family == GMTP_HAL_AF_INET4)
		return c.bytes[0] == GMTP_MCAST_V4_PREFIX_A &&
		       (c.bytes[1] & GMTP_MCAST_V4_MASK_B) == GMTP_MCAST_V4_PREFIX_B;
	if (c.family == GMTP_HAL_AF_INET6)
		return c.bytes[0] == 0xffu &&
		       (c.bytes[1] == GMTP_MCAST_V6_FLAGS_SCOPE ||
			c.bytes[1] == GMTP_MCAST_V6_FLAGS_SCOPE_P);
	return 0;
}

uint8_t gmtp_addr_ipv6_scope(const struct gmtp_hal_addr *a)
{
	if (!a || a->family != GMTP_HAL_AF_INET6 || a->bytes[0] != 0xffu)
		return 0;
	return (uint8_t)(a->bytes[1] & 0x0fu);
}

int gmtp_addr_eq(const struct gmtp_hal_addr *a, const struct gmtp_hal_addr *b)
{
	struct gmtp_hal_addr ca, cb;
	unsigned int n;

	if (!a || !b)
		return 0;
	gmtp_addr_canonical(&ca, a);
	gmtp_addr_canonical(&cb, b);
	if (ca.family != cb.family)
		return 0;
	if (ca.family == GMTP_HAL_AF_UNSPEC)
		return 1;
	n = ca.family == GMTP_HAL_AF_INET6 ? 16u : 4u;
	if (gmtp_hal_memcmp(ca.bytes, cb.bytes, n) != 0)
		return 0;
	if (ca.family == GMTP_HAL_AF_INET6 && ca.scope_id != cb.scope_id)
		return 0;
	return 1;
}

uint32_t gmtp_addr_hash(const struct gmtp_hal_addr *a)
{
	struct gmtp_hal_addr c;
	uint8_t buf[1 + 4 + 16];
	unsigned int n = 0;

	gmtp_addr_clear(&c);
	if (a)
		gmtp_addr_canonical(&c, a);
	buf[n++] = c.family;
	if (c.family == GMTP_HAL_AF_INET6) {
		buf[n++] = (uint8_t)(c.scope_id >> 24);
		buf[n++] = (uint8_t)(c.scope_id >> 16);
		buf[n++] = (uint8_t)(c.scope_id >> 8);
		buf[n++] = (uint8_t)c.scope_id;
		gmtp_hal_memcpy(buf + n, c.bytes, 16);
		n += 16;
	} else if (c.family == GMTP_HAL_AF_INET4) {
		gmtp_hal_memcpy(buf + n, c.bytes, 4);
		n += 4;
	}
	return gmtp_hash_bytes(buf, n);
}

int gmtp_addr_to_ipv4_field(const struct gmtp_hal_addr *a, uint8_t ip[4])
{
	struct gmtp_hal_addr c;

	if (!ip)
		return GMTP_EINVAL;
	gmtp_hal_memset(ip, 0, 4);
	if (!a)
		return GMTP_EINVAL;
	gmtp_addr_canonical(&c, a);
	if (c.family == GMTP_HAL_AF_INET4) {
		gmtp_hal_memcpy(ip, c.bytes, 4);
		return GMTP_OK;
	}
	return GMTP_EINVAL;
}

void gmtp_addr_make_org_mcast(struct gmtp_hal_addr *a, uint8_t family,
			      const uint8_t *key, size_t key_len)
{
	uint32_t h;
	uint8_t ip[16];

	gmtp_addr_clear(a);
	h = gmtp_hash_bytes(key ? key : (const uint8_t *)"", key ? key_len : 0);
	if (family == GMTP_HAL_AF_INET4) {
		uint32_t host = 0xefc00000u | (h & 0x3ffffu);

		if ((host & 0x3ffffu) == 0)
			host |= 1u;
		ip[0] = (uint8_t)(host >> 24);
		ip[1] = (uint8_t)(host >> 16);
		ip[2] = (uint8_t)(host >> 8);
		ip[3] = (uint8_t)host;
		gmtp_addr_set_ipv4(a, ip);
		return;
	}
	if (family != GMTP_HAL_AF_INET6)
		return;
	gmtp_hal_memset(ip, 0, sizeof(ip));
	ip[0] = 0xff;
	ip[1] = GMTP_MCAST_V6_FLAGS_SCOPE;
	ip[4] = (uint8_t)(h >> 24);
	ip[5] = (uint8_t)(h >> 16);
	ip[6] = (uint8_t)(h >> 8);
	ip[7] = (uint8_t)h;
	/* Second mix so neighbouring keys differ in the group-id tail. */
	h ^= 0x9e3779b9u;
	h *= 0x85ebca6bu;
	ip[12] = (uint8_t)(h >> 24);
	ip[13] = (uint8_t)(h >> 16);
	ip[14] = (uint8_t)(h >> 8);
	ip[15] = (uint8_t)h;
	if (ip[4] == 0 && ip[5] == 0 && ip[6] == 0 && ip[7] == 0 &&
	    ip[12] == 0 && ip[13] == 0 && ip[14] == 0 && ip[15] == 0)
		ip[15] = 1;
	gmtp_addr_set_ipv6(a, ip, 0);
}

static uint32_t fold16(uint32_t sum)
{
	while (sum >> 16)
		sum = (sum & 0xffffu) + (sum >> 16);
	return sum;
}

static uint16_t sum_udp_zero_csum(const uint8_t *udp, size_t len)
{
	uint32_t sum = 0;
	size_t i;

	for (i = 0; i + 1 < len; i += 2) {
		if (i == 6)
			continue;
		sum += (uint32_t)(((uint16_t)udp[i] << 8) | udp[i + 1]);
	}
	if ((len & 1u) != 0)
		sum += (uint32_t)udp[len - 1] << 8;
	return (uint16_t)fold16(sum);
}

uint16_t gmtp_addr_udp_checksum(const struct gmtp_hal_addr *src,
				const struct gmtp_hal_addr *dst,
				const uint8_t *udp, size_t udp_len)
{
	struct gmtp_hal_addr s, d;
	uint8_t ph[40];
	size_t phlen;
	uint32_t sum;
	uint16_t csum, ulen;

	if (!src || !dst || !udp || udp_len < 8)
		return 0;
	gmtp_addr_canonical(&s, src);
	gmtp_addr_canonical(&d, dst);
	if (s.family != d.family)
		return 0;
	gmtp_hal_memset(ph, 0, sizeof(ph));
	if (s.family == GMTP_HAL_AF_INET4) {
		if (udp_len > 0xffffu)
			return 0;
		ulen = (uint16_t)udp_len;
		gmtp_hal_memcpy(ph, s.bytes, 4);
		gmtp_hal_memcpy(ph + 4, d.bytes, 4);
		ph[8] = 0;
		ph[9] = GMTP_IPPROTO_UDP;
		ph[10] = (uint8_t)(ulen >> 8);
		ph[11] = (uint8_t)ulen;
		phlen = 12;
	} else if (s.family == GMTP_HAL_AF_INET6) {
		/* IPv6 UDP length is 32 bits; size_t may be wider. */
		if (sizeof(udp_len) > 4 && (udp_len >> 16 >> 16) != 0)
			return 0;
		gmtp_hal_memcpy(ph, s.bytes, 16);
		gmtp_hal_memcpy(ph + 16, d.bytes, 16);
		ph[32] = (uint8_t)(udp_len >> 24);
		ph[33] = (uint8_t)(udp_len >> 16);
		ph[34] = (uint8_t)(udp_len >> 8);
		ph[35] = (uint8_t)udp_len;
		ph[39] = GMTP_IPPROTO_UDP;
		phlen = 40;
	} else {
		return 0;
	}
	sum = (uint32_t)gmtp_wire_inet_sum(ph, phlen) +
	      (uint32_t)sum_udp_zero_csum(udp, udp_len);
	csum = (uint16_t)~fold16(sum);
	if (csum == 0)
		csum = 0xffffu;
	return csum;
}

int gmtp_addr_udp_checksum_ok(const struct gmtp_hal_addr *src,
			      const struct gmtp_hal_addr *dst,
			      const uint8_t *udp, size_t udp_len)
{
	uint16_t got, want;

	if (!udp || udp_len < 8)
		return 0;
	got = (uint16_t)(((uint16_t)udp[6] << 8) | udp[7]);
	if (got == 0)
		return 0;
	want = gmtp_addr_udp_checksum(src, dst, udp, udp_len);
	return want != 0 && want == got;
}
