/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Portable GMTP-UCC rate update. ALPHA = 0.3, BETA = 0.6, GHAMA(C) = C,
 * as in gmtp/common/net/gmtp/gmtp-inter/ucc.h. The kernel currently leaves
 * delta at 0 (a commented-out FIXME); this implementation applies the
 * documented formula:
 *   up = (H/h) * (ALPHA(C - y) - BETA(q / h))
 *   r  = clamp(r_prev + (r_prev * up) / C, 1000, C)
 */
#include "gmtp/cc.h"

static int32_t gmtp_div_round_closest_s32(int32_t n, int32_t d)
{
	if (d == 0)
		return 0;
	if (n >= 0)
		return (n + d / 2) / d;
	return (n - d / 2) / d;
}

static int64_t gmtp_div_s64(int64_t n, int64_t d)
{
	int neg = 0;
	uint64_t un, ud, uq;

	if (d == 0)
		return 0;
	if (n < 0) {
		n = -n;
		neg ^= 1;
	}
	if (d < 0) {
		d = -d;
		neg ^= 1;
	}
	un = (uint64_t)n;
	ud = (uint64_t)d;
	uq = gmtp_hal_div64_u64(un, ud);
	return neg ? -(int64_t)uq : (int64_t)uq;
}

static int32_t gmtp_alpha(int32_t x)
{
	return gmtp_div_round_closest_s32(x * 30, 100);
}

static int32_t gmtp_beta(int32_t x)
{
	return gmtp_div_round_closest_s32(x * 60, 100);
}

int32_t gmtp_ucc_update(struct gmtp_ucc *u, const struct gmtp_ucc_input *in)
{
	int32_t r_prev, c, y, h, H, r;
	int64_t q, alpha_cy, beta_qh, up, delta;

	r_prev = in->r_prev;
	c = in->capacity;
	if (c <= 0)
		c = 1;
	h = in->worst_rtt;
	if (h <= 0)
		h = GMTP_UCC_DEFAULT_RTT_MS;
	H = h;
	if (in->h_user > 0 && in->h_user < H)
		H = in->h_user;

	if (in->elapsed_ms != 0)
		y = gmtp_div_round_closest_s32(in->rcv_bytes * 1000, in->elapsed_ms);
	else
		y = 0;

	q = (int64_t)in->buffer_len * 1000;
	alpha_cy = gmtp_alpha(c - y);
	beta_qh = gmtp_beta((int32_t)gmtp_div_s64(q, h));
	up = (int64_t)gmtp_div_round_closest_s32(H, h) * (alpha_cy - beta_qh);
	delta = gmtp_div_s64(up * (int64_t)r_prev, c);

	r = r_prev + (int32_t)delta;
	if (r < GMTP_UCC_MIN_RATE)
		r = GMTP_UCC_MIN_RATE;
	if (r > c)
		r = c;
	u->rate = r;
	u->y = y;
	return r;
}
