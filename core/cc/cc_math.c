/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * cc_math.c - fixed-point helpers of docs/spec/congestion-control-ccid.md
 * Section 4.5. No 128-bit type, no 64-bit / or % (ADR-0001 R8).
 */
#include "gmtp/cc.h"

uint64_t gmtp_cc_mul_q16(uint64_t x, uint32_t g)
{
	uint64_t hi, lo;

	if (x >= (1ull << 62))
		return UINT64_MAX;
	hi = (x >> 16) * (uint64_t)g;
	lo = ((x & 0xFFFFu) * (uint64_t)g) >> 16;
	if (lo > UINT64_MAX - hi)
		return UINT64_MAX;
	return hi + lo;
}

uint64_t gmtp_cc_div64(uint64_t a, uint64_t b)
{
	return b ? gmtp_hal_div64_u64(a, b) : UINT64_MAX;
}

uint64_t gmtp_cc_muldiv64(uint64_t a, uint32_t b, uint32_t c)
{
	uint64_t q, r, mid, lo, prod, second;
	uint32_t qh, ql;

	if (c == 0)
		return UINT64_MAX;
	q = gmtp_hal_div64_u64(a, c);
	r = a - q * (uint64_t)c;
	qh = (uint32_t)(q >> 32);
	ql = (uint32_t)(q & 0xFFFFFFFFu);
	mid = (uint64_t)qh * (uint64_t)b;
	lo = (uint64_t)ql * (uint64_t)b;
	if (mid >= (1ull << 32) || lo > UINT64_MAX - (mid << 32))
		return UINT64_MAX;
	prod = lo + (mid << 32);
	second = gmtp_hal_div64_u64(r * (uint64_t)b, c);
	if (second > UINT64_MAX - prod)
		return UINT64_MAX;
	return prod + second;
}

int64_t gmtp_cc_smuldiv64(int64_t a, uint32_t b, uint32_t c)
{
	uint64_t mag, q;
	int neg = 0;

	if (a < 0) {
		neg = 1;
		/* |INT64_MIN| is 2^63, which fits in uint64_t. */
		mag = (a == INT64_MIN) ? (1ull << 63) : (uint64_t)(-a);
	} else {
		mag = (uint64_t)a;
	}
	q = gmtp_cc_muldiv64(mag, b, c);
	if (!neg) {
		if (q > (uint64_t)INT64_MAX)
			return INT64_MAX;
		return (int64_t)q;
	}
	if (q > (uint64_t)INT64_MAX + 1ull)
		return INT64_MIN;
	if (q == (uint64_t)INT64_MAX + 1ull)
		return INT64_MIN;
	return -(int64_t)q;
}

uint32_t gmtp_cc_isqrt64(uint64_t x)
{
	uint64_t op = x, res = 0, one;
	unsigned i;

	/* 32 iterations: place bits of the result from 31 down to 0. */
	one = (uint64_t)1 << 62;
	for (i = 0; i < 32; i++) {
		uint64_t cand = res + one;

		if (op >= cand) {
			op -= cand;
			res = cand + one;
		}
		res >>= 1;
		one >>= 2;
	}
	return (uint32_t)res;
}

uint32_t gmtp_cc_icbrt64(uint64_t x)
{
	/* 22 iterations of 3 bits (Hacker's Delight), exact floor(cbrt(x)).
	 * Multiplies only; no division, no recursion. */
	uint64_t y = 0;
	int s;

	for (s = 63; s >= 0; s -= 3) {
		uint64_t b, high;

		y <<= 1;
		/* b = 3*y*(y+1)+1 = (y+1)^3 - y^3. y < 2^22, so 3*y*(y+1)+1
		 * is below 2^46 and fits in 64 bits. */
		b = y * (y + 1ull);
		b = b + b + b + 1ull;
		high = (s == 0) ? x : (x >> (unsigned)s);
		if (high >= b) {
			/* x -= b << s, careful when s == 0 or b << s overflows
			 * the shift (s >= 64 is impossible here). */
			if (s == 0)
				x -= b;
			else if (b <= (UINT64_MAX >> (unsigned)s))
				x -= b << (unsigned)s;
			else
				x = 0;
			y += 1ull;
		}
	}
	return (uint32_t)y;
}

uint64_t gmtp_cc_ewma_q16(uint64_t avg, uint64_t sample, uint32_t g)
{
	uint64_t delta, term;

	if (sample >= avg) {
		delta = sample - avg;
		term = gmtp_cc_mul_q16(delta, g);
		if (term > UINT64_MAX - avg)
			return UINT64_MAX;
		return avg + term;
	}
	delta = avg - sample;
	term = gmtp_cc_mul_q16(delta, g);
	return (term > avg) ? 0 : avg - term;
}

static const uint32_t gmtp_cc_exp_tab[129] = {
	65536u, 61565u, 57835u, 54331u, 51039u, 47947u, 45042u, 42313u,
	39750u, 37341u, 35079u, 32954u, 30957u, 29081u, 27319u, 25664u,
	24109u, 22649u, 21276u, 19987u, 18776u, 17639u, 16570u, 15566u,
	14623u, 13737u, 12905u, 12123u, 11388u, 10698u, 10050u, 9441u,
	8869u, 8332u, 7827u, 7353u, 6907u, 6489u, 6096u, 5726u,
	5380u, 5054u, 4747u, 4460u, 4190u, 3936u, 3697u, 3473u,
	3263u, 3065u, 2879u, 2705u, 2541u, 2387u, 2243u, 2107u,
	1979u, 1859u, 1746u, 1641u, 1541u, 1448u, 1360u, 1278u,
	1200u, 1128u, 1059u, 995u, 935u, 878u, 825u, 775u,
	728u, 684u, 642u, 604u, 567u, 533u, 500u, 470u,
	442u, 415u, 390u, 366u, 344u, 323u, 303u, 285u,
	268u, 252u, 236u, 222u, 209u, 196u, 184u, 173u,
	162u, 153u, 143u, 135u, 127u, 119u, 112u, 105u,
	99u, 93u, 87u, 82u, 77u, 72u, 68u, 64u,
	60u, 56u, 53u, 50u, 47u, 44u, 41u, 39u,
	36u, 34u, 32u, 30u, 28u, 27u, 25u, 23u,
	22u,
};


uint32_t gmtp_cc_exp_neg_q16(uint32_t x_q16)
{
	uint32_t idx, frac, a, b, d;

	/* x in Q16; domain [0, 8). x >= 8 -> 0. Step is 1/16 = 4096 in Q16. */
	if (x_q16 >= (8u * 65536u))
		return 0;
	idx = x_q16 >> 12;           /* floor(x * 16) */
	frac = x_q16 & 0xFFFu;       /* remainder in units of 2^-12 */
	if (idx >= 128)
		return 0;
	a = gmtp_cc_exp_tab[idx];
	b = gmtp_cc_exp_tab[idx + 1];
	if (a < b)
		d = b - a;
	else
		d = a - b;
	/* linear interpolation: a + (b-a) * (frac/4096) */
	d = (uint32_t)gmtp_cc_muldiv64(d, frac, 4096u);
	if (b >= a)
		return a + d;
	return a - d;
}

uint32_t gmtp_cc_rand32(struct gmtp_cc_ctx *c)
{
	uint64_t x;

	if (!c)
		return 0;
	x = c->rng;
	x ^= x >> 12;
	x ^= x << 25;
	x ^= x >> 27;
	c->rng = x;
	/* Upper 32 bits of the 64-bit product (standard xorshift64*). */
	return (uint32_t)((x * 0x2545F4914F6CDD1Dull) >> 32);
}

void gmtp_cc_minmax_reset(struct gmtp_cc_minmax *m, uint64_t t, uint64_t v)
{
	if (!m)
		return;
	m->s[0].t = t;
	m->s[0].v = v;
	m->s[1] = m->s[0];
	m->s[2] = m->s[0];
}

static uint64_t minmax_update(struct gmtp_cc_minmax *m, uint64_t win,
			      uint64_t t, uint64_t v, int is_max)
{
	/* Kathleen Nichols' 3-sample windowed min/max (Linux lib/win_minmax.c),
	 * written from its description for uint64_t values and time. */
	int better;

	if (!m)
		return v;
	better = is_max ? (v >= m->s[0].v) : (v <= m->s[0].v);
	if (better || t - m->s[2].t > win) {
		gmtp_cc_minmax_reset(m, t, v);
		return v;
	}
	if (is_max ? (v >= m->s[1].v) : (v <= m->s[1].v)) {
		m->s[2] = m->s[1] = (struct gmtp_cc_minmax_sample){ t, v };
	} else if (is_max ? (v >= m->s[2].v) : (v <= m->s[2].v)) {
		m->s[2].t = t;
		m->s[2].v = v;
	}
	if (t - m->s[0].t > win) {
		m->s[0] = m->s[1];
		m->s[1] = m->s[2];
		m->s[2].t = t;
		m->s[2].v = v;
		if (t - m->s[0].t > win) {
			m->s[0] = m->s[1];
			m->s[1] = m->s[2];
		}
	} else if (m->s[1].t == m->s[0].t && t - m->s[1].t > (win >> 2)) {
		m->s[2] = m->s[1] = (struct gmtp_cc_minmax_sample){ t, v };
	} else if (m->s[2].t == m->s[1].t && t - m->s[2].t > (win >> 1)) {
		m->s[2].t = t;
		m->s[2].v = v;
	}
	return m->s[0].v;
}

uint64_t gmtp_cc_minmax_running_min(struct gmtp_cc_minmax *m, uint64_t win,
				    uint64_t t, uint64_t v)
{
	return minmax_update(m, win, t, v, 0);
}

uint64_t gmtp_cc_minmax_running_max(struct gmtp_cc_minmax *m, uint64_t win,
				    uint64_t t, uint64_t v)
{
	return minmax_update(m, win, t, v, 1);
}

uint64_t gmtp_cc_minmax_get(const struct gmtp_cc_minmax *m)
{
	return m ? m->s[0].v : 0;
}
