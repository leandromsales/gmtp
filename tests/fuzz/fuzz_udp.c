/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Fuzz target for gmtp_udp_receive() and gmtp_wire_parse().
 * Every input must be rejected or accepted without ASan/UBSan issues, and
 * an accepted datagram must rebuild a matching Shim Checksum.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "gmtp_udp.h"

#define FUZZ_ASSERT(c) do { if (!(c)) abort(); } while (0)

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	struct gmtp_udp_pkt u;
	enum gmtp_udp_rule r;
	uint16_t csum;

	r = gmtp_udp_receive(data, size, 0, &u);
	if (r != GMTP_UDP_OK)
		return 0;
	FUZZ_ASSERT(u.shim.shim_len >= 8);
	FUZZ_ASSERT(u.shim.shim_len <= size);
	csum = gmtp_udp_shim_checksum(data, size);
	FUZZ_ASSERT(csum == u.shim.checksum || csum == 0xffff);
	if (u.has_inner) {
		FUZZ_ASSERT(u.inner.hdr.hdrlen <= u.shim.inner_len);
		FUZZ_ASSERT(u.inner.hdr.type <= GMTP_UDP_MAX_TYPE);
	}
	return 0;
}
