/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * cc_legacy.h - GMTP-MCC (TFRC) and GMTP-UCC congestion control for the
 * portable core (#61). Moved out of cc.h by the CCID framework (#138).
 * The MCC equation is the Waikato/Aberdeen lookup (GPL-2.0-or-later in
 * mcc_equation.c). UCC implements the documented rate update of
 * gmtp-inter/ucc.c, including the delta term that the kernel currently
 * short-circuits to zero (a FIXME there).
 *
 * Existing callers that include gmtp/cc.h still see these declarations
 * because the framework header includes this file.
 */
#ifndef GMTP_CC_LEGACY_H
#define GMTP_CC_LEGACY_H

#include "gmtp_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GMTP_MCC_SMALLEST_P_PPM  100     /* 0.0001, scaled by 1e6 */
#define GMTP_UCC_DEFAULT_RTT_MS  64
#define GMTP_UCC_MIN_RATE        1000    /* B/s floor */

/* Packet size s (bytes), RTT R (us), loss p (scaled by 1e6) -> B/s. */
uint32_t gmtp_mcc_calc_x(uint16_t s, uint32_t rtt, uint32_t p);
uint32_t gmtp_mcc_calc_x_reverse_lookup(uint32_t fvalue);
uint32_t gmtp_mcc_invert_loss_event_rate(uint32_t loss_event_rate);

enum gmtp_mcc_state_kind {
	GMTP_MCC_NO_FEEDBACK = 0,
	GMTP_MCC_SLOW_START,
	GMTP_MCC_CONGESTION_AVOIDANCE
};

struct gmtp_mcc {
	enum gmtp_mcc_state_kind kind;
	uint16_t mss;          /* packet size, bytes */
	uint32_t rtt_us;
	uint32_t p_ppm;        /* loss event rate, scaled by 1e6 */
	uint32_t x_bps;        /* sending rate, bytes/s */
	uint32_t x_recv_bps;   /* measured receive rate, bytes/s */
};

void gmtp_mcc_init(struct gmtp_mcc *m, uint16_t mss, uint32_t rtt_us);
/* Update p and/or rtt (0 leaves the current value) and recompute X. */
uint32_t gmtp_mcc_update(struct gmtp_mcc *m, uint32_t rtt_us, uint32_t p_ppm);
/* RFC 3448: if p == 0, stay in slow start and double, capped by 2 * x_recv. */
uint32_t gmtp_mcc_on_no_loss(struct gmtp_mcc *m, uint32_t x_recv_bps);

struct gmtp_ucc_input {
	int32_t r_prev;      /* previous UCC rate, B/s */
	int32_t capacity;    /* C, B/s */
	int32_t buffer_len;  /* queued bytes */
	int32_t rcv_bytes;   /* bytes received in this interval */
	int32_t elapsed_ms;
	int32_t worst_rtt;   /* h, ms; <= 0 uses GMTP_UCC_DEFAULT_RTT_MS */
	int32_t h_user;      /* cap on H, ms; <= 0 means no cap */
};

struct gmtp_ucc {
	int32_t rate;        /* r, B/s */
	int32_t y;           /* measured input rate, B/s */
};

/* Documented UCC update: r = clamp(r_prev + (r_prev * up)/C, 1000, C). */
int32_t gmtp_ucc_update(struct gmtp_ucc *u, const struct gmtp_ucc_input *in);

#ifdef __cplusplus
}
#endif

#endif /* GMTP_CC_LEGACY_H */
