/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef GMTP_R4_LAYOUT_H
#define GMTP_R4_LAYOUT_H
#define GMTP_R4_WIDTH 3
struct gmtp_r4_a { unsigned int type : 5; };
struct gmtp_r4_b {
	unsigned int hdrlen : GMTP_R4_WIDTH;
};
struct gmtp_r4_c { int x; } __attribute__((packed));
#endif /* GMTP_R4_LAYOUT_H */
