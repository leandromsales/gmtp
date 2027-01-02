/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
#include "gmtp/hash.h"

#define GMTP_FNV_OFFSET 2166136261u
#define GMTP_FNV_PRIME  16777619u

uint32_t gmtp_hash_bytes(const uint8_t *p, size_t n)
{
	uint32_t h = GMTP_FNV_OFFSET;
	size_t i;

	for (i = 0; i < n; i++) {
		h ^= p[i];
		h *= GMTP_FNV_PRIME;
	}
	return h;
}

uint32_t gmtp_hash_flowname(const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN])
{
	return gmtp_hash_bytes(flowname, GMTP_WIRE_FLOWNAME_LEN);
}

uint32_t gmtp_hash_relay_id(const uint8_t relay_id[GMTP_WIRE_RELAY_ID_LEN])
{
	return gmtp_hash_bytes(relay_id, GMTP_WIRE_RELAY_ID_LEN);
}

int gmtp_flowname_eq(const uint8_t a[GMTP_WIRE_FLOWNAME_LEN],
		     const uint8_t b[GMTP_WIRE_FLOWNAME_LEN])
{
	return gmtp_hal_memcmp(a, b, GMTP_WIRE_FLOWNAME_LEN) == 0;
}

void gmtp_flowname_copy(uint8_t dst[GMTP_WIRE_FLOWNAME_LEN],
			const uint8_t src[GMTP_WIRE_FLOWNAME_LEN])
{
	gmtp_hal_memcpy(dst, src, GMTP_WIRE_FLOWNAME_LEN);
}
