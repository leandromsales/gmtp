/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * hash.h - flowname and relay-id helpers for the portable core (#14, #61).
 */
#ifndef GMTP_HASH_H
#define GMTP_HASH_H

#include "gmtp_hal.h"
#include "gmtp/wire.h"

#ifdef __cplusplus
extern "C" {
#endif

/* FNV-1a 32-bit over n bytes. Deterministic on every endianness. */
uint32_t gmtp_hash_bytes(const uint8_t *p, size_t n);

uint32_t gmtp_hash_flowname(const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN]);
uint32_t gmtp_hash_relay_id(const uint8_t relay_id[GMTP_WIRE_RELAY_ID_LEN]);

int gmtp_flowname_eq(const uint8_t a[GMTP_WIRE_FLOWNAME_LEN],
		     const uint8_t b[GMTP_WIRE_FLOWNAME_LEN]);
void gmtp_flowname_copy(uint8_t dst[GMTP_WIRE_FLOWNAME_LEN],
			const uint8_t src[GMTP_WIRE_FLOWNAME_LEN]);

#ifdef __cplusplus
}
#endif

#endif /* GMTP_HASH_H */
