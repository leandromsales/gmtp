/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * ccid2.c - CCID-2 (`cubic`): CUBIC (RFC 9438) in the rate domain with
 * HyStart++ (RFC 9406) slow-start exit (#140, docs/spec/
 * congestion-control-ccid.md Sections 5.3, 8.2.2, 9.2 and 9.4).
 *
 * CUBIC is defined on a congestion window clocked by ACKs. GMTP has
 * periodic feedback, so this CCID runs CUBIC on a virtual window in Q10
 * segments and converts it to a pacing rate. All arithmetic is
 * fixed-point (Section 4.5): no floating point, no 128-bit type, no
 * 64-bit / or % except through gmtp_cc_div64() / gmtp_cc_muldiv64().
 */
#include "gmtp/cc.h"

#define CCID2_S_NOM          1460u
#define CCID2_T_MBI_S        64u
#define CCID2_W_MIN_Q10      (2u * 1024u)          /* 2 segments */
#define CCID2_TU_CLAMP       (1ull << 17)          /* 128 s in 2^-10 s units */
#define CCID2_TU_SHIFT       10u                   /* 2^10 units per second */
#define CCID2_NS_PER_S       1000000000u
#define CCID2_HS_N_SAMPLE    8u
#define CCID2_HS_MIN_THRESH  4000u                 /* 4 ms */
#define CCID2_HS_MAX_THRESH  16000u                /* 16 ms */
#define CCID2_HS_DIVISOR     8u
#define CCID2_HS_CSS_DIV     4u
#define CCID2_HS_CSS_ROUNDS  5u
#define CCID2_NDUPACK        3u
#define CCID2_ST_SS          1u
#define CCID2_ST_CSS         2u
#define CCID2_ST_CA          3u

/* ---- public growth helpers (Section 5.3.2, used by unit tests) ---- */

uint64_t gmtp_ccid2_k_tu(uint64_t w_max_q10, uint64_t w_q10, uint32_t c_q10)
{
	uint64_t dw, arg;

	if (c_q10 == 0)
		c_q10 = GMTP_CC_CUBIC_C_Q10;
	if (w_max_q10 <= w_q10)
		return 0;
	dw = w_max_q10 - w_q10;
	/* K_tu^3 = (W_max - W) * 2^30 / C, time in units of 2^-10 s. */
	arg = gmtp_cc_muldiv64(dw, 1u << 30, c_q10);
	return gmtp_cc_icbrt64(arg);
}

uint64_t gmtp_ccid2_w_cubic_q10(uint64_t w_max_q10, int64_t t_minus_k_tu,
				uint32_t c_q10)
{
	uint64_t adt, cube, term;

	if (c_q10 == 0)
		c_q10 = GMTP_CC_CUBIC_C_Q10;
	if (t_minus_k_tu > (int64_t)CCID2_TU_CLAMP)
		t_minus_k_tu = (int64_t)CCID2_TU_CLAMP;
	if (t_minus_k_tu < -(int64_t)CCID2_TU_CLAMP)
		t_minus_k_tu = -(int64_t)CCID2_TU_CLAMP;
	adt = t_minus_k_tu < 0 ? (uint64_t)(-t_minus_k_tu)
			       : (uint64_t)t_minus_k_tu;
	/* adt <= 2^17, adt^3 <= 2^51, C * adt^3 fits in 64 bits. */
	cube = adt * adt * adt;
	term = gmtp_cc_muldiv64(cube, c_q10, 1u << 30);
	if (t_minus_k_tu >= 0) {
		if (term > UINT64_MAX - w_max_q10)
			return UINT64_MAX;
		return w_max_q10 + term;
	}
	return (term > w_max_q10) ? 0 : w_max_q10 - term;
}

/* ---- private state ---- */

struct ccid2_tx {
	uint64_t w_q10;
	uint64_t w_max_q10;
	uint64_t w_est_q10;
	uint64_t cwnd_prior_q10;
	uint64_t k_tu;
	uint64_t x;
	uint64_t x_recv;
	uint64_t epoch_ns;
	uint64_t last_fb_ns;
	uint64_t last_cong_ns;
	uint64_t nofb_due_ns;
	uint64_t round_start_ns;
	uint32_t rtt_us;
	uint32_t min_rtt_us;
	uint32_t last_round_min_rtt;
	uint32_t curr_round_min_rtt;
	uint32_t rtt_sample_count;
	uint32_t css_baseline_rtt;
	uint32_t css_rounds;
	uint32_t s_true;
	uint32_t s_bytes;
	uint32_t s_pkts;
	uint32_t n_cong;
	uint8_t  state;
	uint8_t  started;
	uint8_t  clr;
	uint8_t  hystart_done;
};

struct ccid2_rx {
	uint32_t ack_seq;
	uint32_t ooo[CCID2_NDUPACK];
	uint8_t  n_ooo;
	uint8_t  have_seq;
	uint8_t  seen_loss;
	uint8_t  new_loss;
	uint64_t last_fb_ns;
	uint64_t last_data_ns;
	uint64_t last_loss_event_ns;
	uint64_t bytes;
	uint64_t x_recv;
	uint32_t pkts;
	uint32_t lost_pkts;
	uint32_t ce_pkts;
	uint32_t rtt_us;
	uint32_t last_tstamp_ms;
	uint32_t last_legacy;
	uint32_t last_interval_us;
	uint32_t p_ppm;
	uint32_t s_true;
	uint32_t s_bytes;
	uint32_t s_pkts;
	uint32_t i_mean;
	uint32_t pkts_since_event;
	uint32_t events;
};

GMTP_HAL_STATIC_ASSERT(sizeof(struct ccid2_tx) <= GMTP_CC_TX_PRIV_MAX,
		       "ccid2_tx must fit in tx_priv");
GMTP_HAL_STATIC_ASSERT(sizeof(struct ccid2_rx) <= GMTP_CC_RX_PRIV_MAX,
		       "ccid2_rx must fit in rx_priv");

static struct ccid2_tx *tx(struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (struct ccid2_tx *)c->priv : 0;
}

static const struct ccid2_tx *ctx_tx(const struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (const struct ccid2_tx *)c->priv : 0;
}

static struct ccid2_rx *rx(struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (struct ccid2_rx *)c->priv : 0;
}

static const struct ccid2_rx *ctx_rx(const struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (const struct ccid2_rx *)c->priv : 0;
}

static const struct gmtp_cc_leg_state *cleg_of(const struct gmtp_cc_ctx *c)
{
	if (!c)
		return 0;
	return (const struct gmtp_cc_leg_state *)((const char *)c -
		GMTP_HAL_OFFSETOF(struct gmtp_cc_leg_state, ctx));
}

uint64_t gmtp_ccid2_window_q10(const struct gmtp_cc_ctx *c)
{
	const struct ccid2_tx *s = ctx_tx(c);

	return s ? s->w_q10 : 0;
}

uint64_t gmtp_ccid2_w_max_q10(const struct gmtp_cc_ctx *c)
{
	const struct ccid2_tx *s = ctx_tx(c);

	return s ? s->w_max_q10 : 0;
}

uint64_t gmtp_ccid2_w_est_q10(const struct gmtp_cc_ctx *c)
{
	const struct ccid2_tx *s = ctx_tx(c);

	return s ? s->w_est_q10 : 0;
}

uint64_t gmtp_ccid2_k_tu_state(const struct gmtp_cc_ctx *c)
{
	const struct ccid2_tx *s = ctx_tx(c);

	return s ? s->k_tu : 0;
}

static uint16_t ccid2_s_nom(const struct gmtp_cc_ctx *c)
{
	uint32_t s = CCID2_S_NOM;

	if (c->params && c->params->s_nominal)
		s = c->params->s_nominal;
	if (c->mss && c->mss < s)
		s = c->mss;
	if (s == 0)
		s = 1;
	if (s > 65535u)
		s = 65535u;
	return (uint16_t)s;
}

static uint32_t ccid2_t_mbi(const struct gmtp_cc_ctx *c)
{
	if (c->params && c->params->t_mbi_s)
		return c->params->t_mbi_s;
	return CCID2_T_MBI_S;
}

static uint32_t ccid2_c_q10(const struct gmtp_cc_ctx *c)
{
	if (c->params && c->params->cubic_c_q10)
		return c->params->cubic_c_q10;
	return GMTP_CC_CUBIC_C_Q10;
}

static uint32_t ccid2_beta_q16(const struct gmtp_cc_ctx *c)
{
	if (c->params && c->params->cubic_beta_q16)
		return c->params->cubic_beta_q16;
	return GMTP_CC_Q16_BETA;
}

static uint32_t ccid2_alpha_q16(uint32_t beta_q16)
{
	uint32_t one = GMTP_CC_Q16_1;
	uint32_t den, num;

	if (beta_q16 >= one)
		return 0;
	den = one + beta_q16;
	num = 3u * (one - beta_q16);
	return (uint32_t)gmtp_cc_muldiv64(num, one, den);
}

static int ccid2_fast_conv(const struct gmtp_cc_ctx *c)
{
	return !c->params || (c->params->flags & GMTP_CC_F_FAST_CONV);
}

static int ccid2_hystart(const struct gmtp_cc_ctx *c)
{
	return !c->params || (c->params->flags & GMTP_CC_F_HYSTART);
}

static uint64_t ccid2_floor(const struct gmtp_cc_ctx *c)
{
	if (c->params && c->params->rate_min)
		return c->params->rate_min;
	if (c->media_rate)
		return gmtp_cc_div64(c->media_rate, 4);
	return 0;
}

static uint64_t ccid2_x_mbi(const struct gmtp_cc_ctx *c, uint32_t s_true)
{
	uint32_t t = ccid2_t_mbi(c);

	if (t == 0)
		t = CCID2_T_MBI_S;
	if (s_true == 0)
		s_true = ccid2_s_nom(c);
	return gmtp_cc_div64(s_true, t);
}

static uint32_t sat_u32_rate(uint64_t x)
{
	if (x == 0)
		return 0;
	if (x >= 0xFFFFFFFFull)
		return 0xFFFFFFFEu;
	return (uint32_t)x;
}

static uint64_t apply_clamp(const struct gmtp_cc_ctx *c, uint64_t x,
			    uint32_t s_true)
{
	uint64_t fl = ccid2_floor(c);
	uint64_t mbi = ccid2_x_mbi(c, s_true);
	uint32_t iv;

	if (x < mbi)
		x = mbi;
	if (fl && x < fl)
		x = fl;
	if (c->max_tx_rate && x > c->max_tx_rate)
		x = c->max_tx_rate;
	if (c->params && c->params->rate_max && x > c->params->rate_max)
		x = c->params->rate_max;
	iv = c->params ? c->params->min_interval_us : 0;
	if (iv) {
		uint64_t cap = gmtp_cc_div64((uint64_t)s_true * 1000000ull, iv);

		if (cap && x > cap)
			x = cap;
	}
	return x;
}

static uint32_t s_of(const struct gmtp_cc_ctx *c, const struct ccid2_tx *s)
{
	uint32_t st = s && s->s_true ? s->s_true : ccid2_s_nom(c);

	return st ? st : 1;
}

static uint32_t rtt_of(const struct gmtp_cc_ctx *c, const struct ccid2_tx *s)
{
	if (s && s->rtt_us)
		return s->rtt_us;
	if (c->start_srtt_us)
		return c->start_srtt_us;
	return 100000u;
}

/* W_q10 = X * R * 1024 / s  (R in seconds = rtt_us / 1e6). */
static uint64_t rate_to_w(uint64_t x, uint32_t rtt_us, uint32_t s)
{
	uint64_t bytes;

	if (rtt_us == 0)
		rtt_us = 1;
	if (s == 0)
		s = 1;
	bytes = gmtp_cc_muldiv64(x, rtt_us, 1000000u);
	return gmtp_cc_muldiv64(bytes, 1024u, s);
}

/* X = W_q10 * s * 1e6 / (R_us * 1024). */
static uint64_t w_to_rate(uint64_t w_q10, uint32_t rtt_us, uint32_t s)
{
	uint64_t bytes;

	if (rtt_us == 0)
		rtt_us = 1;
	if (s == 0)
		s = 1;
	bytes = gmtp_cc_muldiv64(w_q10, s, 1024u);
	return gmtp_cc_muldiv64(bytes, 1000000u, rtt_us);
}

static void sync_rate(struct gmtp_cc_ctx *c, struct ccid2_tx *s)
{
	uint32_t st = s_of(c, s);
	uint32_t rtt = rtt_of(c, s);
	uint64_t x, clamped;

	x = w_to_rate(s->w_q10, rtt, st);
	clamped = apply_clamp(c, x, st);
	s->x = clamped;
	/* Rebase the window only when a clamp actually moved the rate,
	 * so 1000 CA steps stay within the 0.5 % bound of Section 11.2. */
	if (clamped != x) {
		s->w_q10 = rate_to_w(clamped, rtt, st);
		if (s->w_q10 < CCID2_W_MIN_Q10)
			s->w_q10 = CCID2_W_MIN_Q10;
	}
}

static uint32_t rtt_ewma900(uint32_t avg, uint32_t sample)
{
	uint64_t acc;

	if (sample == 0)
		return avg;
	if (avg == 0)
		return sample;
	acc = (uint64_t)900u * (uint64_t)avg + (uint64_t)100u * (uint64_t)sample;
	return (uint32_t)gmtp_cc_div64(acc, 1000u);
}

static uint32_t sample_rtt(const struct gmtp_cc_fb *fb)
{
	uint32_t r = fb->rtt_us;

	if ((fb->flags & GMTP_CC_FB_ELAPSED_VALID) && r > fb->elapsed_us)
		r -= fb->elapsed_us;
	return r;
}

/* RFC 6928 IW: min(10 s, max(2 s, 14600)) bytes. */
static uint64_t initial_w_q10(const struct gmtp_cc_ctx *c, uint32_t rtt_us)
{
	uint32_t s = ccid2_s_nom(c);
	uint32_t two_s, ten_s, iw;

	if (c->start_rate)
		return rate_to_w(c->start_rate, rtt_us, s);
	two_s = s * 2u;
	ten_s = s * 10u;
	iw = two_s > 14600u ? two_s : 14600u;
	if (iw > ten_s)
		iw = ten_s;
	return gmtp_cc_div64((uint64_t)iw << 10, s);
}

static void arm_nofb(struct gmtp_cc_ctx *c, struct ccid2_tx *s, uint64_t now_ns)
{
	uint32_t rtt = rtt_of(c, s);
	uint32_t st = s_of(c, s);
	uint64_t a, b, x = s->x ? s->x : 1;

	a = (uint64_t)rtt * 4ull;
	b = gmtp_cc_div64(2ull * (uint64_t)st * 1000000ull, x);
	s->nofb_due_ns = now_ns + (a > b ? a : b) * 1000ull;
}

static void begin_round(struct ccid2_tx *s, uint64_t now_ns)
{
	s->last_round_min_rtt = s->curr_round_min_rtt;
	s->curr_round_min_rtt = 0;
	s->rtt_sample_count = 0;
	s->round_start_ns = now_ns;
}

static int slot_usable(const struct gmtp_cc_ctx *c, unsigned i, uint64_t now_ns)
{
	const struct gmtp_cc_leg_state *l = cleg_of(c);
	const struct gmtp_cc_reporter_slot *sl;
	uint64_t iv;

	if (!l || i >= GMTP_CC_MAX_REPORTERS)
		return 0;
	sl = &l->slots[i];
	if (!sl->used || sl->excluded)
		return 0;
	if (!sl->confirmed || (sl->last.flags & GMTP_CC_FB_LEGACY))
		return 0;
	iv = 4ull * 1000000000ull;
	if (c->ops && c->ops->next_timer_ns) {
		uint64_t due = c->ops->next_timer_ns(c, now_ns);

		if (due > now_ns)
			iv = (due - now_ns) * 2ull;
	}
	if (now_ns && sl->last_fb_ns && now_ns - sl->last_fb_ns > iv)
		return 0;
	return 1;
}

/* ---- CUBIC window update ---- */

static void enter_ca_from_ss(struct gmtp_cc_ctx *c, struct ccid2_tx *s,
			     uint64_t now_ns)
{
	(void)c;
	s->state = CCID2_ST_CA;
	s->hystart_done = 1;
	s->w_max_q10 = s->w_q10;
	s->w_est_q10 = s->w_q10;
	s->cwnd_prior_q10 = s->w_q10;
	s->k_tu = 0;
	s->epoch_ns = now_ns;
}

static void cubic_on_congestion(struct gmtp_cc_ctx *c, struct ccid2_tx *s,
				uint64_t now_ns)
{
	uint32_t beta = ccid2_beta_q16(c);
	uint32_t c_q10 = ccid2_c_q10(c);
	uint64_t w = s->w_q10;
	uint64_t w_max_prev = s->w_max_q10;
	uint32_t factor;

	s->cwnd_prior_q10 = w;
	if (ccid2_fast_conv(c) && w_max_prev && w < w_max_prev) {
		/* W_max = W * (1 + beta) / 2, Q16 factor rounded nearest. */
		factor = (GMTP_CC_Q16_1 + beta + 1u) >> 1;
		s->w_max_q10 = gmtp_cc_mul_q16(w, factor);
	} else {
		s->w_max_q10 = w;
	}
	w = gmtp_cc_mul_q16(w, beta);
	if (w < CCID2_W_MIN_Q10)
		w = CCID2_W_MIN_Q10;
	s->w_q10 = w;
	s->w_est_q10 = w;
	s->k_tu = gmtp_ccid2_k_tu(s->w_max_q10, s->w_q10, c_q10);
	s->epoch_ns = now_ns;
	s->last_cong_ns = now_ns;
	s->n_cong++;
	s->state = CCID2_ST_CA;
	s->hystart_done = 1;
	s->css_rounds = 0;
	s->css_baseline_rtt = 0;
	sync_rate(c, s);
}

static uint64_t elapsed_plus_rtt_tu(const struct ccid2_tx *s, uint32_t rtt_us,
				    uint64_t now_ns)
{
	uint64_t elapsed, rtt_ns;

	if (now_ns < s->epoch_ns)
		elapsed = 0;
	else
		elapsed = now_ns - s->epoch_ns;
	rtt_ns = (uint64_t)rtt_us * 1000ull;
	if (elapsed > UINT64_MAX - rtt_ns)
		elapsed = UINT64_MAX;
	else
		elapsed += rtt_ns;
	return gmtp_cc_muldiv64(elapsed, 1u << CCID2_TU_SHIFT, CCID2_NS_PER_S);
}

/* Delivered volume in Q10 segments (bytes * 1024 / s). */
static uint64_t segments_q10_of(uint64_t recv_rate, uint32_t interval_us, uint32_t s)
{
	uint64_t bytes;

	if (s == 0)
		s = 1;
	if (interval_us == 0)
		interval_us = 1;
	bytes = gmtp_cc_muldiv64(recv_rate, interval_us, 1000000u);
	return gmtp_cc_muldiv64(bytes, 1024u, s);
}

/* CA increment: (target - W) / W per delivered segment, in Q10.
 * segs_q10 is bytes*1024/s, so delta_q10 = segs_q10 * (target - W) / W. */
static uint64_t inc_towards(uint64_t w, uint64_t target, uint64_t segs_q10)
{
	uint64_t dw, delta;

	if (target <= w || segs_q10 == 0 || w == 0)
		return w;
	dw = target - w;
	if (dw && segs_q10 > gmtp_cc_div64(UINT64_MAX, dw))
		delta = UINT64_MAX;
	else
		delta = gmtp_cc_div64(dw * segs_q10, w);
	if (delta > UINT64_MAX - w)
		return UINT64_MAX;
	return w + delta;
}

static void cubic_grow(struct gmtp_cc_ctx *c, struct ccid2_tx *s,
		       uint64_t recv_rate, uint32_t interval_us,
		       uint32_t rtt_us, uint64_t now_ns)
{
	uint32_t st = s_of(c, s);
	uint64_t segs, w, target, hi, w_cubic, t_tu;
	int64_t offs;

	if (rtt_us == 0)
		rtt_us = rtt_of(c, s);
	segs = segments_q10_of(recv_rate, interval_us, st);
	w = s->w_q10 ? s->w_q10 : CCID2_W_MIN_Q10;

	if (s->state == CCID2_ST_SS || s->state == CCID2_ST_CSS) {
		uint64_t add = segs;

		if (s->state == CCID2_ST_CSS)
			add = gmtp_cc_div64(add, CCID2_HS_CSS_DIV);
		if (add > UINT64_MAX - s->w_q10)
			s->w_q10 = UINT64_MAX;
		else
			s->w_q10 += add;
		sync_rate(c, s);
		return;
	}

	t_tu = elapsed_plus_rtt_tu(s, rtt_us, now_ns);
	offs = (int64_t)t_tu - (int64_t)s->k_tu;
	w_cubic = gmtp_ccid2_w_cubic_q10(s->w_max_q10, offs, ccid2_c_q10(c));

	if (s->cwnd_prior_q10 && s->w_est_q10 >= s->cwnd_prior_q10) {
		/* alpha = 1 */
		if (segs && w)
			s->w_est_q10 += gmtp_cc_div64(
				gmtp_cc_muldiv64(segs, 16u * GMTP_CC_Q16_1, 1024u), w);
	} else if (segs && w) {
		uint32_t alpha = ccid2_alpha_q16(ccid2_beta_q16(c));

		s->w_est_q10 += gmtp_cc_div64(
			gmtp_cc_muldiv64(segs, 16u * alpha, 1024u), w);
	}
	target = w_cubic;
	if (s->w_est_q10 > target)
		target = s->w_est_q10;
	if (target < w)
		target = w;
	hi = gmtp_cc_mul_q16(w, GMTP_CC_Q16_15);
	if (hi < w)
		hi = UINT64_MAX;
	if (target > hi)
		target = hi;
	s->w_q10 = inc_towards(w, target, segs);
	sync_rate(c, s);
}

/* ---- HyStart++ (RFC 9406), rounds = one RTT of feedback ---- */

static int hystart_delay_increase(const struct ccid2_tx *s)
{
	uint32_t thresh, last, cur;

	if (s->rtt_sample_count == 0 || s->last_round_min_rtt == 0 ||
	    s->curr_round_min_rtt == 0)
		return 0;
	/* RFC requires N_RTT_SAMPLE samples; with one feedback per RTT
	 * a GMTP round often has a single sample, so the test also runs
	 * at round end once at least one sample is present. */
	if (s->rtt_sample_count < CCID2_HS_N_SAMPLE &&
	    s->rtt_sample_count < 1)
		return 0;
	last = s->last_round_min_rtt;
	cur = s->curr_round_min_rtt;
	thresh = last / CCID2_HS_DIVISOR;
	if (thresh < CCID2_HS_MIN_THRESH)
		thresh = CCID2_HS_MIN_THRESH;
	if (thresh > CCID2_HS_MAX_THRESH)
		thresh = CCID2_HS_MAX_THRESH;
	return cur >= last + thresh;
}

static void hystart_on_sample(struct gmtp_cc_ctx *c, struct ccid2_tx *s,
			      uint32_t rtt_us, uint64_t now_ns)
{
	uint32_t rtt = rtt_of(c, s);
	uint64_t round_ns;

	if (!ccid2_hystart(c) || s->hystart_done)
		return;
	if (s->state != CCID2_ST_SS && s->state != CCID2_ST_CSS)
		return;
	if (rtt_us == 0)
		return;
	round_ns = (uint64_t)(rtt ? rtt : 100000u) * 1000ull;
	if (now_ns >= s->round_start_ns &&
	    now_ns - s->round_start_ns >= round_ns) {
		if (s->state == CCID2_ST_SS &&
		    (s->rtt_sample_count >= CCID2_HS_N_SAMPLE ||
		     s->rtt_sample_count >= 1) &&
		    hystart_delay_increase(s)) {
			s->css_baseline_rtt = s->curr_round_min_rtt;
			s->state = CCID2_ST_CSS;
			s->css_rounds = 1; /* partial round counts */
		} else if (s->state == CCID2_ST_CSS) {
			if (s->curr_round_min_rtt && s->css_baseline_rtt &&
			    s->curr_round_min_rtt < s->css_baseline_rtt) {
				s->css_baseline_rtt = 0;
				s->state = CCID2_ST_SS;
				s->css_rounds = 0;
			} else {
				s->css_rounds++;
				if (s->css_rounds >= CCID2_HS_CSS_ROUNDS)
					enter_ca_from_ss(c, s, now_ns);
			}
		}
		begin_round(s, now_ns);
	}
	if (s->curr_round_min_rtt == 0 || rtt_us < s->curr_round_min_rtt)
		s->curr_round_min_rtt = rtt_us;
	s->rtt_sample_count++;
	if (s->state == CCID2_ST_SS &&
	    s->rtt_sample_count >= CCID2_HS_N_SAMPLE &&
	    hystart_delay_increase(s)) {
		s->css_baseline_rtt = s->curr_round_min_rtt;
		s->state = CCID2_ST_CSS;
		s->css_rounds = 1;
	} else if (s->state == CCID2_ST_CSS &&
		   s->curr_round_min_rtt && s->css_baseline_rtt &&
		   s->curr_round_min_rtt < s->css_baseline_rtt) {
		s->css_baseline_rtt = 0;
		s->state = CCID2_ST_SS;
		s->css_rounds = 0;
	}
}

static int cong_recent(const struct ccid2_tx *s, uint32_t rtt_us, uint64_t now_ns)
{
	uint64_t win;

	if (!s->last_cong_ns)
		return 0;
	win = (uint64_t)(rtt_us ? rtt_us : 100000u) * 1000ull;
	return now_ns - s->last_cong_ns < win;
}

static int fb_is_cong(const struct gmtp_cc_ctx *c, const struct gmtp_cc_fb *fb)
{
	if (fb->flags & GMTP_CC_FB_NEW_LOSS)
		return 1;
	if (c->params && c->params->ecn &&
	    (fb->flags & GMTP_CC_FB_ECN_VALID) && fb->ce_pkts > 0)
		return 1;
	return 0;
}

/* ---- ops ---- */

static int ccid2_validate(const struct gmtp_cc_params *p,
			  uint64_t media_rate, uint64_t max_tx_rate)
{
	(void)max_tx_rate;
	if (!p)
		return GMTP_OK;
	if ((p->mask & ~GMTP_CC_P_ALL) != 0)
		return GMTP_EINVAL;
	if ((p->flags & ~(GMTP_CC_F_FAST_CONV | GMTP_CC_F_HYSTART |
			  GMTP_CC_PREF_STRICT)) != 0)
		return GMTP_EINVAL;
	if (p->ecn > 2)
		return GMTP_EINVAL;
	if (p->s_nominal > 65535u)
		return GMTP_EINVAL;
	if (p->t_mbi_s > 3600u)
		return GMTP_EINVAL;
	if ((p->mask & GMTP_CC_P_CUBIC_C) &&
	    (p->cubic_c_q10 == 0 || p->cubic_c_q10 > 65535u))
		return GMTP_EINVAL;
	if ((p->mask & GMTP_CC_P_CUBIC_BETA) &&
	    (p->cubic_beta_q16 == 0 || p->cubic_beta_q16 >= GMTP_CC_Q16_1))
		return GMTP_EINVAL;
	if (p->rate_min == 0 && media_rate == 0)
		return GMTP_EINVAL;
	return GMTP_OK;
}

static void ccid2_tx_init(struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	struct ccid2_tx *s = tx(c);
	uint32_t rtt;

	if (!s)
		return;
	gmtp_hal_memset(s, 0, sizeof(*s));
	rtt = c->start_srtt_us ? c->start_srtt_us : 100000u;
	s->rtt_us = rtt;
	s->min_rtt_us = rtt;
	s->w_q10 = initial_w_q10(c, rtt);
	if (s->w_q10 < CCID2_W_MIN_Q10)
		s->w_q10 = CCID2_W_MIN_Q10;
	s->w_max_q10 = s->w_q10;
	s->w_est_q10 = s->w_q10;
	s->state = CCID2_ST_SS;
	s->started = 1;
	s->clr = 0xFF;
	s->last_fb_ns = now_ns;
	s->epoch_ns = now_ns;
	s->round_start_ns = now_ns;
	s->s_true = ccid2_s_nom(c);
	sync_rate(c, s);
	arm_nofb(c, s, now_ns);
}

static int mcast_pick(struct gmtp_cc_ctx *c, uint64_t now_ns,
		      const struct gmtp_cc_fb **ctrl, int *any_cong,
		      uint8_t *clr)
{
	const struct gmtp_cc_leg_state *l = cleg_of(c);
	unsigned i;
	uint64_t best = UINT64_MAX;
	int any = 0;

	*any_cong = 0;
	*clr = 0xFF;
	*ctrl = 0;
	if (!l)
		return 0;
	for (i = 0; i < GMTP_CC_MAX_REPORTERS; i++) {
		const struct gmtp_cc_reporter_slot *sl = &l->slots[i];

		if (!slot_usable(c, i, now_ns))
			continue;
		if (fb_is_cong(c, &sl->last))
			*any_cong = 1;
		if (sl->last.recv_rate < best) {
			best = sl->last.recv_rate;
			*ctrl = &sl->last;
			*clr = (uint8_t)i;
		}
		any = 1;
	}
	return any;
}

static void ccid2_on_feedback(struct gmtp_cc_ctx *c, const struct gmtp_cc_fb *fb,
			      uint64_t now_ns)
{
	struct ccid2_tx *s = tx(c);
	const struct gmtp_cc_fb *use = fb;
	uint32_t rtt, interval;
	int cong = 0;
	uint8_t clr;

	if (!s || !fb)
		return;
	if (fb->flags & GMTP_CC_FB_LEGACY)
		return;
	if (c->leg == GMTP_CC_LEG_MCAST) {
		int any_cong = 0;

		if (mcast_pick(c, now_ns, &use, &any_cong, &clr)) {
			s->clr = clr;
			cong = any_cong || fb_is_cong(c, fb);
		} else {
			use = fb;
			cong = fb_is_cong(c, fb);
			s->clr = fb->reporter < GMTP_CC_MAX_REPORTERS
				 ? fb->reporter : 0xFF;
		}
	} else {
		cong = fb_is_cong(c, fb);
		s->clr = 0xFF;
	}
	if (!use)
		use = fb;
	rtt = sample_rtt(use);
	if (rtt) {
		s->rtt_us = s->rtt_us ? rtt_ewma900(s->rtt_us, rtt) : rtt;
		if (s->min_rtt_us == 0 || rtt < s->min_rtt_us)
			s->min_rtt_us = rtt;
	}
	s->x_recv = use->recv_rate;
	interval = use->interval_us ? use->interval_us : 1;
	hystart_on_sample(c, s, rtt ? rtt : s->rtt_us, now_ns);
	if (cong) {
		if (!cong_recent(s, rtt_of(c, s), now_ns))
			cubic_on_congestion(c, s, now_ns);
		/* A second event in the same RTT is ignored (no extra reduction
		 * and no CA growth on that sample). */
	} else {
		cubic_grow(c, s, use->recv_rate, interval, rtt_of(c, s), now_ns);
	}
	s->last_fb_ns = now_ns;
	arm_nofb(c, s, now_ns);
}

static void ccid2_on_nofeedback(struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	struct ccid2_tx *s = tx(c);
	uint64_t half, mbi;
	uint32_t st;

	if (!s || !s->started)
		return;
	if (now_ns < s->nofb_due_ns)
		return;
	st = s_of(c, s);
	half = s->x >> 1;
	mbi = ccid2_x_mbi(c, st);
	if (half < mbi)
		half = mbi;
	s->x = apply_clamp(c, half, st);
	s->w_q10 = rate_to_w(s->x, rtt_of(c, s), st);
	if (s->w_q10 < CCID2_W_MIN_Q10)
		s->w_q10 = CCID2_W_MIN_Q10;
	arm_nofb(c, s, now_ns);
}

static void ccid2_on_sent(struct gmtp_cc_ctx *c, uint32_t bytes, bool app_limited,
			  uint64_t now_ns)
{
	struct ccid2_tx *s = tx(c);

	(void)now_ns;
	(void)app_limited;
	if (!s)
		return;
	s->s_bytes += bytes;
	s->s_pkts++;
	if (s->s_pkts)
		s->s_true = (uint32_t)gmtp_cc_div64(s->s_bytes, s->s_pkts);
}

static uint64_t ccid2_rep_rate(const struct gmtp_cc_ctx *c)
{
	const struct ccid2_tx *s = ctx_tx(c);

	return s ? s->x : 0;
}

static uint64_t ccid2_pacing(const struct gmtp_cc_ctx *c)
{
	return ccid2_rep_rate(c);
}

static uint64_t ccid2_next_timer(const struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	const struct ccid2_tx *s = ctx_tx(c);

	if (!s)
		return now_ns + 1000000000ull;
	return s->nofb_due_ns > now_ns ? s->nofb_due_ns : now_ns;
}

/* ---- RX half ---- */

static void ccid2_rx_init(struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	struct ccid2_rx *s = rx(c);

	if (!s)
		return;
	gmtp_hal_memset(s, 0, sizeof(*s));
	s->last_fb_ns = now_ns;
	s->rtt_us = c->start_srtt_us ? c->start_srtt_us : 0;
	s->s_true = ccid2_s_nom(c);
}

static void update_rx_rtt(struct ccid2_rx *s, uint32_t tstamp_ms, uint64_t now_ns)
{
	uint64_t now_ms, sample_us;

	if (!tstamp_ms)
		return;
	now_ms = gmtp_cc_div64(now_ns, 1000000u);
	if (now_ms <= tstamp_ms)
		return;
	sample_us = (now_ms - tstamp_ms) * 1000ull;
	if (sample_us > 0xFFFFFFFFull)
		sample_us = 0xFFFFFFFFull;
	s->rtt_us = rtt_ewma900(s->rtt_us, (uint32_t)sample_us);
	s->last_tstamp_ms = tstamp_ms;
}

static int seq_gt(uint32_t a, uint32_t b)
{
	return (int32_t)(a - b) > 0;
}

static void note_loss_event(struct ccid2_rx *s, uint32_t lost, uint64_t now_ns)
{
	uint64_t rtt_ns;
	int new_event;

	s->lost_pkts += lost;
	s->seen_loss = 1;
	rtt_ns = (uint64_t)(s->rtt_us ? s->rtt_us : 1000u) * 1000ull;
	new_event = !s->last_loss_event_ns ||
		    now_ns - s->last_loss_event_ns >= rtt_ns;
	if (!new_event)
		return;
	s->new_loss = 1;
	s->last_loss_event_ns = now_ns;
	s->events++;
	if (s->pkts_since_event) {
		if (s->i_mean == 0)
			s->i_mean = s->pkts_since_event;
		else
			s->i_mean = (s->i_mean + s->pkts_since_event) / 2u;
		s->pkts_since_event = 0;
	}
	if (s->i_mean)
		s->p_ppm = (uint32_t)gmtp_cc_div64(1000000ull, s->i_mean);
	else
		s->p_ppm = 1000000u;
}

static void ccid2_on_data(struct gmtp_cc_ctx *c, uint32_t seq, uint32_t tstamp_ms,
			  uint32_t bytes, uint8_t ecn, uint64_t now_ns)
{
	struct ccid2_rx *s = rx(c);
	uint32_t gap;

	if (!s)
		return;
	s->bytes += bytes;
	s->pkts++;
	s->s_bytes += bytes;
	s->s_pkts++;
	if (s->s_pkts)
		s->s_true = (uint32_t)gmtp_cc_div64(s->s_bytes, s->s_pkts);
	s->pkts_since_event++;
	s->last_data_ns = now_ns;
	update_rx_rtt(s, tstamp_ms, now_ns);
	if (ecn == 3)
		s->ce_pkts++;
	if (!s->have_seq) {
		s->have_seq = 1;
		s->ack_seq = seq;
		return;
	}
	if (seq == s->ack_seq)
		return;
	if (!seq_gt(seq, s->ack_seq))
		return;
	if (seq == s->ack_seq + 1u) {
		s->ack_seq = seq;
		/* Drain consecutive ooo. */
		for (;;) {
			unsigned i, found = CCID2_NDUPACK;

			for (i = 0; i < s->n_ooo; i++) {
				if (s->ooo[i] == s->ack_seq + 1u) {
					found = i;
					break;
				}
			}
			if (found >= s->n_ooo)
				break;
			s->ack_seq++;
			s->ooo[found] = s->ooo[s->n_ooo - 1u];
			s->n_ooo--;
		}
		return;
	}
	/* Out of order: record, declare losses once NDUPACK higher seqs. */
	if (s->n_ooo < CCID2_NDUPACK) {
		s->ooo[s->n_ooo] = seq;
		s->n_ooo++;
	} else if (seq_gt(seq, s->ooo[0])) {
		s->ooo[0] = seq;
	}
	if (s->n_ooo >= CCID2_NDUPACK) {
		gap = seq - (s->ack_seq + 1u);
		if (gap > 0 && gap < 1000000u)
			note_loss_event(s, gap, now_ns);
		s->ack_seq = seq;
		s->n_ooo = 0;
	}
}

static bool ccid2_fb_due(const struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	const struct ccid2_rx *s = ctx_rx(c);
	uint32_t iv_us, rtt;

	if (!s)
		return 0;
	if (s->new_loss)
		return 1;
	if (c->params && c->params->fb_interval_ms)
		iv_us = c->params->fb_interval_ms * 1000u;
	else {
		rtt = s->rtt_us ? s->rtt_us : 1000;
		iv_us = rtt;
	}
	return now_ns - s->last_fb_ns >= (uint64_t)iv_us * 1000ull;
}

static uint32_t rx_legacy(const struct gmtp_cc_ctx *c, const struct ccid2_rx *s)
{
	uint64_t x_eq, lim, out;
	uint32_t rtt, st;

	if (s->pkts == 0 && s->x_recv == 0 && s->last_legacy == 0 &&
	    s->last_interval_us == 0)
		return 0;
	rtt = s->rtt_us ? s->rtt_us : 1000;
	st = s->s_true ? s->s_true : ccid2_s_nom(c);
	lim = s->x_recv > (UINT64_MAX >> 1) ? UINT64_MAX : s->x_recv * 2ull;
	if (s->p_ppm == 0 || !s->seen_loss)
		out = lim;
	else {
		/* Section 8.2.2: min(X_eq, 2 X_recv) with the TFRC equation. */
		x_eq = gmtp_ccid1_calc_x_sp(ccid2_s_nom(c), rtt, s->p_ppm, st,
					    60u);
		out = x_eq < lim ? x_eq : lim;
	}
	(void)c;
	return sat_u32_rate(out);
}

static void ccid2_build_fb(struct gmtp_cc_ctx *c, struct gmtp_cc_fb *out,
			   uint64_t now_ns)
{
	struct ccid2_rx *s = rx(c);
	uint64_t delta_us, xr;
	uint32_t interval_us;

	if (!s || !out)
		return;
	gmtp_hal_memset(out, 0, sizeof(*out));
	delta_us = (now_ns > s->last_fb_ns)
		   ? gmtp_cc_div64(now_ns - s->last_fb_ns, 1000u) : 0;
	interval_us = delta_us > 0xFFFFFFFFull ? 0xFFFFFFFEu : (uint32_t)delta_us;
	if (interval_us == 0)
		interval_us = 1;
	xr = gmtp_cc_muldiv64(s->bytes, 1000000u, interval_us);
	s->x_recv = xr;
	s->last_interval_us = interval_us;
	out->recv_rate = xr;
	out->interval_us = interval_us;
	out->rtt_us = s->rtt_us;
	if (s->last_data_ns && now_ns >= s->last_data_ns) {
		uint64_t el = gmtp_cc_div64(now_ns - s->last_data_ns, 1000u);

		out->elapsed_us = el > 0xFFFFFFFFull ? 0xFFFFFFFEu : (uint32_t)el;
		out->flags |= GMTP_CC_FB_ELAPSED_VALID;
	}
	out->loss_event_rate_ppm = s->p_ppm;
	out->recv_pkts = s->pkts;
	out->lost_pkts = s->lost_pkts;
	out->ce_pkts = s->ce_pkts;
	out->ccid = GMTP_CCID_CUBIC;
	if (s->ce_pkts)
		out->flags |= GMTP_CC_FB_ECN_VALID;
	if (s->new_loss)
		out->flags |= GMTP_CC_FB_NEW_LOSS;
	s->last_legacy = rx_legacy(c, s);
	out->legacy_rate = s->last_legacy;
	s->bytes = 0;
	s->pkts = 0;
	s->lost_pkts = 0;
	s->ce_pkts = 0;
	s->new_loss = 0;
	s->last_fb_ns = now_ns;
}

static uint32_t ccid2_legacy_rate(const struct gmtp_cc_ctx *c)
{
	const struct ccid2_rx *s = ctx_rx(c);

	return s ? s->last_legacy : 0;
}

static void ccid2_get_metrics(const struct gmtp_cc_ctx *c,
			      struct gmtp_cc_metrics *m)
{
	if (!m)
		return;
	gmtp_hal_memset(m, 0, sizeof(*m));
	m->ccid = GMTP_CCID_CUBIC;
	if (c->params && c->params->min_interval_us)
		m->flags |= GMTP_CC_MET_F_MIN_INTERVAL;
	if (c->role == GMTP_CC_ROLE_TX) {
		const struct ccid2_tx *s = ctx_tx(c);

		if (s) {
			m->allowed_rate = s->x;
			m->pacing_rate = s->x;
			m->recv_rate = s->x_recv;
			m->srtt_us = s->rtt_us;
			m->min_rtt_us = s->min_rtt_us;
			m->n_cong_events = s->n_cong;
			m->state = s->state;
			m->limiting_reporter = s->clr == 0xFF ? 0 : s->clr;
		}
	} else {
		const struct ccid2_rx *s = ctx_rx(c);

		if (s) {
			m->allowed_rate = s->last_legacy;
			m->recv_rate = s->x_recv;
			m->srtt_us = s->rtt_us;
			m->loss_ppm = s->p_ppm;
			m->state = s->seen_loss ? 2 : 1;
		}
	}
}

const struct gmtp_cc_ops gmtp_ccid2_ops = {
	.version = GMTP_CC_OPS_VERSION,
	.size = (uint16_t)sizeof(struct gmtp_cc_ops),
	.ccid = GMTP_CCID_CUBIC,
	.flags = GMTP_CC_OPS_F_MCAST_OK,
	.name = "cubic",
	.tx_priv_size = (uint32_t)sizeof(struct ccid2_tx),
	.rep_priv_size = 0,
	.rx_priv_size = (uint32_t)sizeof(struct ccid2_rx),
	.validate_params = ccid2_validate,
	.tx_init = ccid2_tx_init,
	.rep_init = 0,
	.on_feedback = ccid2_on_feedback,
	.on_nofeedback = ccid2_on_nofeedback,
	.on_sent = ccid2_on_sent,
	.rep_rate = ccid2_rep_rate,
	.pacing_rate = ccid2_pacing,
	.next_timer_ns = ccid2_next_timer,
	.rx_init = ccid2_rx_init,
	.on_data = ccid2_on_data,
	.fb_due = ccid2_fb_due,
	.build_fb = ccid2_build_fb,
	.legacy_rate = ccid2_legacy_rate,
	.get_metrics = ccid2_get_metrics
};

