/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Kernel ABI cross-check (issue #67): compile the kernel's own uapi header
 * (linux/patches/host-linux-net-next-latest/include/uapi/linux/gmtp.h) and
 * compare it with the portable codec.
 *
 *   test_kernel_layout sizes   sizeof() of every variable header and the
 *                              kernel's gmtp_packet_hdr_variable_len() must
 *                              match gmtp_wire_varlen().
 *   test_kernel_layout bytes   a struct gmtp_hdr filled through the kernel
 *                              bit fields must equal gmtp_wire_build(). This
 *                              holds for the little-endian GCC/Clang layout
 *                              the Linux GMTP wire uses; on big-endian
 *                              targets the kernel layout is NOT the wire
 *                              format, so the test prints the difference
 *                              and reports "skipped" (see vectors README).
 */
#include <stdio.h>
#include <string.h>

#include "gmtp_test.h"
#include "gmtp_wire.h"

#if defined(__linux__) && defined(__has_include)
#if __has_include(<linux/types.h>)
#define HAVE_KERNEL_UAPI 1
#endif
#endif

#ifdef HAVE_KERNEL_UAPI
#include <linux/types.h>
#include "uapi/linux/gmtp.h"

GMTP_TEST(test_sizes)
{
	unsigned int t;

	GMTP_CHECK_EQ_U(sizeof(struct gmtp_hdr), GMTP_WIRE_FIXED_LEN);
	GMTP_CHECK_EQ_U(sizeof(struct gmtp_hdr_relay), GMTP_WIRE_RELAY_LEN);
	GMTP_CHECK_EQ_U(GMTP_MAX_RELAY_NUM, GMTP_WIRE_MAX_RELAYS);
	GMTP_CHECK_EQ_U(GMTP_PKT_INVALID, GMTP_WIRE_INVALID);
	GMTP_CHECK_EQ_U(GMTP_PKT_DATA, GMTP_WIRE_DATA);
	GMTP_CHECK_EQ_U(GMTP_PKT_FEEDBACK, GMTP_WIRE_FEEDBACK);
	GMTP_CHECK_EQ_U(GMTP_IPPROTO_IANA, GMTP_WIRE_IPPROTO_IANA);
	GMTP_CHECK_EQ_U(GMTP_IPPROTO_EXPERIMENTAL, GMTP_WIRE_IPPROTO_EXPERIMENTAL);
	for (t = 0; t <= GMTP_PKT_INVALID; t++)
		GMTP_CHECK_EQ_U(gmtp_packet_hdr_variable_len((__u8)t), gmtp_wire_varlen(t));
}

/* Returns the number of differing bytes. */
static int compare_bytes(int verbose)
{
	struct gmtp_hdr kh;
	struct gmtp_wire_pkt p;
	uint8_t wire[64];
	const uint8_t *kb = (const uint8_t *)&kh;
	int diff = 0, i;

	memset(&kh, 0, sizeof(kh));
	kh.version = 1;
	kh.type = GMTP_PKT_DATA;
	kh.hdrlen = 1316 & 0x7ff;
	kh.server_rtt = 0xabc;
	kh.pull = 1;
	kh.relay = 0;
	/* Ports are __be16 in the kernel: store network-order bytes. */
	((uint8_t *)&kh.sport)[0] = 0x13; ((uint8_t *)&kh.sport)[1] = 0x89;
	((uint8_t *)&kh.dport)[0] = 0xe2; ((uint8_t *)&kh.dport)[1] = 0x58;
	kh.seq = 0x01020304;		/* host order, as output.c does */
	kh.transm_r = 0xa0b0c0d0;
	memcpy(kh.flowname, "1234567812345678", 16);

	memset(&p, 0, sizeof(p));
	p.hdr.version = 1;
	p.hdr.type = GMTP_WIRE_DATA;
	p.hdr.hdrlen = 1316 & 0x7ff;
	p.hdr.server_rtt = 0xabc;
	p.hdr.pull = 1;
	p.hdr.sport = 5001;
	p.hdr.dport = 0xe258;
	p.hdr.seq = 0x01020304;
	p.hdr.transm_r = 0xa0b0c0d0;
	memcpy(p.hdr.flowname, "1234567812345678", 16);
	memset(wire, 0, sizeof(wire));
	/* hdrlen 1316 > 64-byte buffer: build into a large one, compare 36. */
	{
		static uint8_t big[2048];
		if (gmtp_wire_build(&p, big, sizeof(big)) == 0)
			return -1;
		memcpy(wire, big, GMTP_WIRE_FIXED_LEN);
	}
	for (i = 0; i < GMTP_WIRE_FIXED_LEN; i++) {
		if (kb[i] != wire[i]) {
			diff++;
			if (verbose)
				printf("  byte %2d: kernel struct %02x, wire %02x\n",
				       i, kb[i], wire[i]);
		}
	}
	return diff;
}

GMTP_TEST(test_bytes)
{
	GMTP_CHECK_EQ_U(compare_bytes(1), 0);
}

static int little_endian(void)
{
	const uint16_t one = 1;
	return *(const uint8_t *)&one == 1;
}

int main(int argc, char **argv)
{
	if (argc > 1 && strcmp(argv[1], "bytes") == 0) {
		if (!little_endian()) {
			int d = compare_bytes(1);
			printf("big-endian target: kernel struct gmtp_hdr differs from "
			       "the wire format in %d of 36 bytes; a big-endian "
			       "build of the current kernel code would not "
			       "interoperate (see tests/vectors/README.md)\n", d);
			return GMTP_TEST_SKIP_CODE;
		}
		GMTP_RUN(test_bytes);
	} else {
		GMTP_RUN(test_sizes);
	}
	return GMTP_TEST_SUMMARY();
}
#else
int main(void)
{
	printf("kernel uapi headers not available on this platform: skipped\n");
	return GMTP_TEST_SKIP_CODE;
}
#endif
