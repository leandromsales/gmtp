/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Fuzz target for the GMTP header parser (issue #67).
 *
 * Built as a libFuzzer target with clang (-fsanitize=fuzzer) or linked with
 * fuzz/standalone_main.c for compilers without libFuzzer (GCC, MSVC). AFL++
 * can drive the same entry point through afl-clang-fast.
 *
 * Properties checked on every input:
 *   1. gmtp_wire_parse() never reads outside the input (ASan) and has no
 *      undefined behaviour (UBSan).
 *   2. An accepted packet has hdrlen within the input and at least the
 *      minimum for its type and relay count.
 *   3. Rebuilding an accepted header gives a header that parses to the same
 *      fields, and rebuilding that again is byte-identical (idempotence).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "gmtp_wire.h"

#define FUZZ_ASSERT(c) do { if (!(c)) abort(); } while (0)

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static struct gmtp_wire_pkt p, q;
	static uint8_t b1[GMTP_WIRE_MAX_HDR_LEN + 1], b2[GMTP_WIRE_MAX_HDR_LEN + 1];
	size_t n1, n2;

	if (gmtp_wire_parse(data, size, &p) != GMTP_WIRE_OK)
		return 0;
	FUZZ_ASSERT(p.hdr.hdrlen <= size);
	FUZZ_ASSERT(p.hdr.hdrlen >= gmtp_wire_needed_hdrlen(&p));
	FUZZ_ASSERT(p.payload_off + p.payload_len == size);

	n1 = gmtp_wire_build(&p, b1, sizeof(b1));
	FUZZ_ASSERT(n1 == p.hdr.hdrlen);
	FUZZ_ASSERT(gmtp_wire_parse(b1, n1, &q) == GMTP_WIRE_OK);
	FUZZ_ASSERT(memcmp(&p.hdr, &q.hdr, sizeof(p.hdr)) == 0);
	n2 = gmtp_wire_build(&q, b2, sizeof(b2));
	FUZZ_ASSERT(n2 == n1 && memcmp(b1, b2, n1) == 0);
	return 0;
}
