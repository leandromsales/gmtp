/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * ccid3.c - CCID-3 (`bbr`): BBR (draft-ietf-ccwg-bbr-07) in the rate
 * domain with multicast-safe probing (#141, docs/spec/
 * congestion-control-ccid.md Sections 5.4, 8.2.2, 9.2 and 9.4).
 *
 * BBR is already rate-based. This CCID maps the draft's state machine
 * onto GMTP's periodic feedback, using a windowed max delivery rate
 * and min RTT, and approximating the congestion window as a rate cap.
 * All arithmetic is fixed-point (Section 4.5): no floating point, no
 * 128-bit type, no 64-bit / or % except through gmtp_cc_div64() /
 * gmtp_cc_muldiv64(). The 32-bit remainder `gmtp_cc_rand32(c) % 1001`
 * for bw_probe_wait is allowed (Section 6.3 rule 6).
 */
#include "gmtp/cc.h"

#define CCID3_S_NOM            1460u
#define CCID3_T_MBI_S          64u
#define CCID3_LOSS_THRESH_PPM  20000u
#define CCID3_STARTUP_LOSS_N   6u
#define CCID3_FULL_BW_CNT      3u
#define CCID3_MAXBW_CYCLES     2u
#define CCID3_MINRTT_NS        10000000000ull /* MinRTTFilterLen = 10 s */
#define CCID3_PROBE_RTT_NS     200000000ull   /* ProbeRTTDuration = 200 ms */
#define CCID3_PROBE_WAIT_NS    2000000000ull  /* 2 s */
#define CCID3_MS_NS            1000000ull
#define CCID3_NDUPACK          3u

/* ---- private state ---- */

#define C3_STARTED   (1u << 0)
#define C3_ROUND     (1u << 1)
#define C3_APP_LIM   (1u << 2)
#define C3_IDLE      (1u << 3)
#define C3_INFL      (1u << 4)
#define C3_BW_INIT   (1u << 5)
#define C3_RTT_INIT  (1u << 6)
#define C3_LOSS_CUT  (1u << 7)
#define C3_HAS(s, b) (((s)->flags & (b)) != 0)
#define C3_SET(s, b) ((s)->flags |= (uint8_t)(b))
#define C3_CLR(s, b) ((s)->flags &= (uint8_t)~(uint8_t)(b))

struct ccid3_tx {
	struct gmtp_cc_minmax bw_filt;
	struct gmtp_cc_minmax rtt_filt;
	uint64_t max_bw;
	uint64_t full_bw;
	uint64_t pacing;
	uint64_t bound_bytes;
	uint64_t sent_since_fb;
	uint64_t inflight;
	uint64_t last_fb_ns;
	uint64_t round_start_ns;
	uint64_t state_ns;
	uint64_t cruise_end_ns;
	uint64_t min_rtt_stamp_ns;
	uint64_t nofb_due_ns;
	uint32_t rtt_us;
	uint32_t min_rtt_us;
	uint32_t gain_q16;
	uint32_t loss_ppm;
	uint32_t ce_ppm;
	uint32_t rnd_recv;
	uint32_t rnd_lost;
	uint32_t rnd_ce;
	uint32_t s_true;
	uint32_t s_bytes;
	uint32_t s_pkts;
	uint32_t n_cong;
	uint32_t bw_cycle;
	uint32_t last_recv_rate;
	uint8_t  state;
	uint8_t  prev_state;
	uint8_t  clr;
	uint8_t  full_bw_cnt;
	uint8_t  rounds_in_state;
	uint8_t  flags;
};

struct ccid3_rep {
	struct gmtp_cc_minmax bw_filt;
	struct gmtp_cc_minmax rtt_filt;
	uint32_t recv_pkts, lost_pkts, ce_pkts;
	uint8_t  used;
	uint8_t  bw_init;
	uint8_t  rtt_init;
	uint8_t  pad;
};

struct ccid3_rx {
	uint32_t ack_seq;
	uint32_t ooo[CCID3_NDUPACK];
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

GMTP_HAL_STATIC_ASSERT(sizeof(struct ccid3_tx) <= GMTP_CC_TX_PRIV_MAX,
		       "ccid3_tx must fit in tx_priv");
GMTP_HAL_STATIC_ASSERT(sizeof(struct ccid3_rep) <= GMTP_CC_REP_PRIV_MAX,
		       "ccid3_rep must fit in rep_priv");
GMTP_HAL_STATIC_ASSERT(sizeof(struct ccid3_rx) <= GMTP_CC_RX_PRIV_MAX,
		       "ccid3_rx must fit in rx_priv");

static struct ccid3_tx *tx(struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (struct ccid3_tx *)c->priv : 0;
}

static const struct ccid3_tx *ctx_tx(const struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (const struct ccid3_tx *)c->priv : 0;
}

static struct ccid3_rx *rx(struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (struct ccid3_rx *)c->priv : 0;
}

static const struct ccid3_rx *ctx_rx(const struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (const struct ccid3_rx *)c->priv : 0;
}

static const struct gmtp_cc_leg_state *cleg_of(const struct gmtp_cc_ctx *c)
{
	if (!c)
		return 0;
	return (const struct gmtp_cc_leg_state *)((const char *)c -
		GMTP_HAL_OFFSETOF(struct gmtp_cc_leg_state, ctx));
}

static struct gmtp_cc_leg_state *leg_of(struct gmtp_cc_ctx *c)
{
	if (!c)
		return 0;
	return (struct gmtp_cc_leg_state *)((char *)c -
		GMTP_HAL_OFFSETOF(struct gmtp_cc_leg_state, ctx));
}

static struct ccid3_rep *rep_priv(struct gmtp_cc_ctx *c, unsigned slot)
{
	struct gmtp_cc_leg_state *l = leg_of(c);

	if (!l || slot >= GMTP_CC_MAX_REPORTERS)
		return 0;
	return (struct ccid3_rep *)(l->rep_priv + slot * GMTP_CC_REP_PRIV_MAX);
}

static const struct ccid3_rep *crep_priv(const struct gmtp_cc_ctx *c,
					 unsigned slot)
{
	const struct gmtp_cc_leg_state *l = cleg_of(c);

	if (!l || slot >= GMTP_CC_MAX_REPORTERS)
		return 0;
	return (const struct ccid3_rep *)(l->rep_priv +
					  slot * GMTP_CC_REP_PRIV_MAX);
}

static uint64_t bound_rate_of(const struct ccid3_tx *s);
static uint64_t advertised_of(const struct gmtp_cc_ctx *c,
			      const struct ccid3_tx *s);
static uint64_t apply_clamp(const struct gmtp_cc_ctx *c, uint64_t x,
			    uint32_t s_true);
static uint32_t s_of(const struct gmtp_cc_ctx *c, const struct ccid3_tx *s);
static int ccid3_passive(const struct gmtp_cc_ctx *c);

uint8_t gmtp_ccid3_state(const struct gmtp_cc_ctx *c)
{
	const struct ccid3_tx *s = ctx_tx(c);

	return s ? s->state : 0;
}

uint64_t gmtp_ccid3_max_bw(const struct gmtp_cc_ctx *c)
{
	const struct ccid3_tx *s = ctx_tx(c);

	return s ? s->max_bw : 0;
}

uint32_t gmtp_ccid3_min_rtt_us(const struct gmtp_cc_ctx *c)
{
	const struct ccid3_tx *s = ctx_tx(c);

	return s ? s->min_rtt_us : 0;
}

uint32_t gmtp_ccid3_pacing_gain_q16(const struct gmtp_cc_ctx *c)
{
	const struct ccid3_tx *s = ctx_tx(c);

	return s ? s->gain_q16 : 0;
}

uint64_t gmtp_ccid3_bound_rate(const struct gmtp_cc_ctx *c)
{
	const struct ccid3_tx *s = ctx_tx(c);

	return s ? bound_rate_of(s) : 0;
}

/* ---- parameter accessors ---- */

static uint16_t ccid3_s_nom(const struct gmtp_cc_ctx *c)
{
	uint32_t s = CCID3_S_NOM;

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

static uint32_t ccid3_t_mbi(const struct gmtp_cc_ctx *c)
{
	if (c->params && c->params->t_mbi_s)
		return c->params->t_mbi_s;
	return CCID3_T_MBI_S;
}

static uint32_t ccid3_startup_gain(const struct gmtp_cc_ctx *c)
{
	if (c->params && c->params->bbr_startup_gain_q16)
		return c->params->bbr_startup_gain_q16;
	return GMTP_CC_Q16_277;
}

static uint32_t ccid3_loss_thresh(const struct gmtp_cc_ctx *c)
{
	if (c->params && c->params->bbr_loss_thresh_ppm)
		return c->params->bbr_loss_thresh_ppm;
	return CCID3_LOSS_THRESH_PPM;
}

static uint32_t ccid3_beta(const struct gmtp_cc_ctx *c)
{
	if (c->params && c->params->bbr_beta_q16)
		return c->params->bbr_beta_q16;
	return GMTP_CC_Q16_BETA;
}

static uint32_t ccid3_headroom(const struct gmtp_cc_ctx *c)
{
	if (c->params && c->params->bbr_headroom_q16)
		return c->params->bbr_headroom_q16;
	return 9830u; /* 0.15 */
}

static int ccid3_passive(const struct gmtp_cc_ctx *c)
{
	return c->params && c->params->probe_rtt == 1;
}

static uint64_t ccid3_floor(const struct gmtp_cc_ctx *c)
{
	if (c->params && c->params->rate_min)
		return c->params->rate_min;
	if (c->media_rate)
		return gmtp_cc_div64(c->media_rate, 4);
	return 0;
}

static uint64_t ccid3_x_mbi(const struct gmtp_cc_ctx *c, uint32_t s_true)
{
	uint32_t t = ccid3_t_mbi(c);

	if (t == 0)
		t = CCID3_T_MBI_S;
	if (s_true == 0)
		s_true = ccid3_s_nom(c);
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
	uint64_t fl = ccid3_floor(c);
	uint64_t mbi = ccid3_x_mbi(c, s_true);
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

static uint32_t s_of(const struct gmtp_cc_ctx *c, const struct ccid3_tx *s)
{
	uint32_t st = s && s->s_true ? s->s_true : ccid3_s_nom(c);

	return st ? st : 1;
}

static uint32_t rtt_of(const struct gmtp_cc_ctx *c, const struct ccid3_tx *s)
{
	if (s && s->min_rtt_us)
		return s->min_rtt_us;
	if (s && s->rtt_us)
		return s->rtt_us;
	if (c->start_srtt_us)
		return c->start_srtt_us;
	return 100000u;
}

static uint32_t sample_rtt(const struct gmtp_cc_fb *fb)
{
	uint32_t r = fb->rtt_us;

	if ((fb->flags & GMTP_CC_FB_ELAPSED_VALID) && r > fb->elapsed_us)
		r -= fb->elapsed_us;
	return r;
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

static uint32_t ppm_of(uint32_t num, uint32_t den)
{
	if (den == 0)
		return 0;
	return (uint32_t)gmtp_cc_muldiv64(num, 1000000u, den);
}

static uint32_t gain_of_state(const struct gmtp_cc_ctx *c, uint8_t state)
{
	switch (state) {
	case GMTP_CCID3_ST_STARTUP:
		return ccid3_startup_gain(c);
	case GMTP_CCID3_ST_DRAIN:
		return GMTP_CC_Q16_05;
	case GMTP_CCID3_ST_PROBEBW_DOWN:
		return GMTP_CC_Q16_090;
	case GMTP_CCID3_ST_PROBEBW_CRUISE:
	case GMTP_CCID3_ST_PROBEBW_REFILL:
	case GMTP_CCID3_ST_PROBERTT:
		return GMTP_CC_Q16_1;
	case GMTP_CCID3_ST_PROBEBW_UP:
		return GMTP_CC_Q16_125;
	default:
		return GMTP_CC_Q16_1;
	}
}

static uint64_t bdp_bytes(const struct ccid3_tx *s)
{
	uint32_t rtt = s->min_rtt_us ? s->min_rtt_us : (s->rtt_us ? s->rtt_us : 1);

	if (!s->max_bw)
		return 0;
	return gmtp_cc_muldiv64(s->max_bw, rtt, 1000000u);
}

static uint64_t initial_bw(const struct gmtp_cc_ctx *c, uint32_t rtt_us)
{
	uint32_t s = ccid3_s_nom(c);
	uint32_t two_s, ten_s, iw;

	if (c->start_rate)
		return c->start_rate;
	if (rtt_us == 0)
		rtt_us = 100000u;
	two_s = s * 2u;
	ten_s = s * 10u;
	iw = two_s > 14600u ? two_s : 14600u;
	if (iw > ten_s)
		iw = ten_s;
	return gmtp_cc_muldiv64(iw, 1000000u, rtt_us);
}

static void arm_nofb(struct gmtp_cc_ctx *c, struct ccid3_tx *s, uint64_t now_ns)
{
	uint32_t rtt = rtt_of(c, s);
	uint64_t wait = (uint64_t)rtt * 4ull * 1000ull;

	if (wait < 20000000ull)
		wait = 20000000ull;
	s->nofb_due_ns = now_ns + wait;
}

static void enter_state(struct gmtp_cc_ctx *c, struct ccid3_tx *s,
			uint8_t st, uint64_t now_ns)
{
	s->prev_state = s->state;
	s->state = st;
	s->state_ns = now_ns;
	s->rounds_in_state = 0;
	s->gain_q16 = gain_of_state(c, st);
	if (st == GMTP_CCID3_ST_PROBEBW_DOWN) {
		s->bw_cycle++;
		if (!s->bw_cycle)
			s->bw_cycle = 1;
	}
	if (st == GMTP_CCID3_ST_PROBEBW_CRUISE) {
		uint32_t extra_ms = gmtp_cc_rand32(c) % 1001u;

		s->cruise_end_ns = now_ns + CCID3_PROBE_WAIT_NS +
				   (uint64_t)extra_ms * CCID3_MS_NS;
	}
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

static void note_bw_sample(struct gmtp_cc_minmax *filt, uint8_t *flags,
			   uint8_t bit, uint64_t cycle, uint64_t sample,
			   int app_limited, uint64_t cur_max)
{
	uint64_t t = cycle ? cycle : 1;
	int inited = flags && (*flags & bit);

	if (!sample)
		return;
	if (app_limited && inited && sample < cur_max)
		return;
	if (!inited) {
		gmtp_cc_minmax_reset(filt, t, sample);
		if (flags)
			*flags |= bit;
		return;
	}
	(void)gmtp_cc_minmax_running_max(filt, CCID3_MAXBW_CYCLES, t, sample);
}

static void note_rtt_sample(struct gmtp_cc_minmax *filt, uint8_t *flags,
			    uint8_t bit, uint64_t now_ns, uint32_t rtt_us)
{
	int inited = flags && (*flags & bit);

	if (!rtt_us)
		return;
	if (!inited) {
		gmtp_cc_minmax_reset(filt, now_ns, rtt_us);
		if (flags)
			*flags |= bit;
		return;
	}
	(void)gmtp_cc_minmax_running_min(filt, CCID3_MINRTT_NS, now_ns, rtt_us);
}

static uint64_t bound_rate_of(const struct ccid3_tx *s)
{
	if (s->bound_bytes && s->min_rtt_us)
		return gmtp_cc_muldiv64(s->bound_bytes, 1000000u, s->min_rtt_us);
	return s->max_bw;
}

static uint64_t advertised_of(const struct gmtp_cc_ctx *c,
			      const struct ccid3_tx *s)
{
	uint64_t adv = s->max_bw;
	uint64_t br = bound_rate_of(s);
	uint64_t cap;

	if (br && br < adv)
		adv = br;
	if (s->state == GMTP_CCID3_ST_PROBERTT && !ccid3_passive(c)) {
		cap = gmtp_cc_mul_q16(s->max_bw, GMTP_CC_Q16_05);
		if (cap && adv > cap)
			adv = cap;
	}
	return apply_clamp(c, adv, s_of(c, s));
}

static uint32_t sat_u32(uint64_t x)
{
	return x > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)x;
}

static void update_inflight(struct ccid3_tx *s, const struct gmtp_cc_fb *fb)
{
	uint64_t delivered, interval;

	interval = fb->interval_us ? fb->interval_us : 1;
	delivered = gmtp_cc_muldiv64(fb->recv_rate, (uint32_t)interval,
				     1000000u);
	if (s->sent_since_fb > delivered)
		s->inflight = s->sent_since_fb - delivered;
	else
		s->inflight = 0;
	C3_SET(s, C3_INFL);
	s->sent_since_fb = 0;
	s->last_recv_rate = sat_u32(fb->recv_rate);
}

static void recompute_rates(struct gmtp_cc_ctx *c, struct ccid3_tx *s)
{
	uint64_t raw, cap, bdp;
	uint32_t st = s_of(c, s);
	uint32_t one_minus_hr;

	if (!s->gain_q16)
		s->gain_q16 = gain_of_state(c, s->state);
	/* pacing = gain * max_bw * 0.99 (Section 5.4.2 item 1). */
	raw = gmtp_cc_mul_q16(s->max_bw, s->gain_q16);
	raw = gmtp_cc_mul_q16(raw, GMTP_CC_Q16_099);

	bdp = bdp_bytes(s);
	if (s->bound_bytes == 0 && bdp)
		s->bound_bytes = bdp;
	/* ProbeRTT rate cap: 0.5 * max_bw (Section 5.4.2 item 3). */
	if (s->state == GMTP_CCID3_ST_PROBERTT && !ccid3_passive(c)) {
		cap = gmtp_cc_mul_q16(s->max_bw, GMTP_CC_Q16_05);
		if (cap && raw > cap)
			raw = cap;
	}

	/* Loss / headroom bound as a rate cap (Section 5.4.2 item 4). */
	if (C3_HAS(s, C3_LOSS_CUT)) {
		cap = bound_rate_of(s);
		if (s->state == GMTP_CCID3_ST_PROBEBW_CRUISE ||
		    s->state == GMTP_CCID3_ST_PROBEBW_DOWN) {
			one_minus_hr = GMTP_CC_Q16_1 - ccid3_headroom(c);
			cap = gmtp_cc_mul_q16(cap, one_minus_hr);
		}
		if (cap && raw > cap)
			raw = cap;
	}

	s->pacing = apply_clamp(c, raw, st);
}

static void apply_loss_cut(struct gmtp_cc_ctx *c, struct ccid3_tx *s)
{
	uint64_t bdp, cut, from;

	bdp = bdp_bytes(s);
	from = (s->flags & C3_INFL) && s->inflight ? s->inflight : s->bound_bytes;
	if (!from)
		from = bdp;
	cut = gmtp_cc_mul_q16(from, ccid3_beta(c));
	if (bdp && cut < bdp)
		cut = bdp;
	s->bound_bytes = cut;
	C3_SET(s, C3_LOSS_CUT);
	s->n_cong++;
}

static int high_loss_round(const struct gmtp_cc_ctx *c, const struct ccid3_tx *s)
{
	uint32_t thresh = ccid3_loss_thresh(c);

	if (s->loss_ppm > thresh && s->rnd_lost >= CCID3_STARTUP_LOSS_N)
		return 1;
	if (c->params && c->params->ecn && s->ce_ppm > thresh &&
	    s->rnd_ce >= CCID3_STARTUP_LOSS_N)
		return 1;
	return 0;
}

static int loss_over_thresh(const struct gmtp_cc_ctx *c, const struct ccid3_tx *s)
{
	uint32_t thresh = ccid3_loss_thresh(c);

	if (s->loss_ppm > thresh)
		return 1;
	if (c->params && c->params->ecn && s->ce_ppm > thresh)
		return 1;
	return 0;
}

static int drained_with_headroom(const struct gmtp_cc_ctx *c,
				 const struct ccid3_tx *s)
{
	uint64_t bdp = bdp_bytes(s);
	uint64_t target;
	uint32_t one_minus_hr;

	if (!(s->flags & C3_INFL))
		return s->rounds_in_state >= 1;
	if (!bdp)
		return 1;
	one_minus_hr = GMTP_CC_Q16_1 - ccid3_headroom(c);
	target = gmtp_cc_mul_q16(bdp, one_minus_hr);
	if (s->bound_bytes) {
		uint64_t alt = gmtp_cc_mul_q16(s->bound_bytes, one_minus_hr);

		if (alt && alt < target)
			target = alt;
	}
	return s->inflight <= bdp && s->inflight <= target;
}

static int inflight_over_bound(const struct ccid3_tx *s)
{
	uint64_t bdp, bound;

	if (!(s->flags & C3_INFL))
		return 0;
	bdp = bdp_bytes(s);
	bound = s->bound_bytes ? s->bound_bytes : bdp;
	if (!bound)
		return 0;
	return s->inflight > bound;
}

static void on_round_end(struct gmtp_cc_ctx *c, struct ccid3_tx *s,
			 uint64_t now_ns)
{
	s->rounds_in_state++;
	C3_SET(s, C3_ROUND);

	if (s->state == GMTP_CCID3_ST_STARTUP) {
		/* Full-bandwidth test: growth < 1.25 for 3 rounds. */
		if (s->full_bw &&
		    s->max_bw < gmtp_cc_mul_q16(s->full_bw, GMTP_CC_Q16_125)) {
			s->full_bw_cnt++;
		} else {
			s->full_bw = s->max_bw;
			s->full_bw_cnt = 0;
		}
	}

	if (loss_over_thresh(c, s))
		apply_loss_cut(c, s);

	s->round_start_ns = now_ns;
}

static void clear_round_counts(struct ccid3_tx *s)
{
	/* Keep loss_ppm / ce_ppm as the last completed round for metrics. */
	s->rnd_recv = 0;
	s->rnd_lost = 0;
	s->rnd_ce = 0;
}

static void maybe_end_round(struct gmtp_cc_ctx *c, struct ccid3_tx *s,
			    uint64_t now_ns)
{
	uint32_t rtt = rtt_of(c, s);
	uint64_t round_ns = (uint64_t)rtt * 1000ull;

	if (!round_ns)
		round_ns = 100000000ull;
	if (now_ns >= s->round_start_ns &&
	    now_ns - s->round_start_ns >= round_ns)
		on_round_end(c, s, now_ns);
}

static void maybe_probe_rtt(struct gmtp_cc_ctx *c, struct ccid3_tx *s,
			    uint64_t now_ns)
{
	if (ccid3_passive(c))
		return;
	if (s->state == GMTP_CCID3_ST_PROBERTT)
		return;
	if (!s->min_rtt_stamp_ns)
		return;
	if (now_ns < s->min_rtt_stamp_ns)
		return;
	if (now_ns - s->min_rtt_stamp_ns >= CCID3_MINRTT_NS)
		enter_state(c, s, GMTP_CCID3_ST_PROBERTT, now_ns);
}

static void advance_machine(struct gmtp_cc_ctx *c, struct ccid3_tx *s,
			    uint64_t now_ns)
{
	switch (s->state) {
	case GMTP_CCID3_ST_STARTUP:
		if (s->full_bw_cnt >= CCID3_FULL_BW_CNT ||
		    ((s->flags & C3_ROUND) && high_loss_round(c, s)))
			enter_state(c, s, GMTP_CCID3_ST_DRAIN, now_ns);
		break;
	case GMTP_CCID3_ST_DRAIN:
		if (((s->flags & C3_INFL) && s->inflight <= bdp_bytes(s)) ||
		    (!(s->flags & C3_INFL) && s->rounds_in_state >= 1))
			enter_state(c, s, GMTP_CCID3_ST_PROBEBW_DOWN, now_ns);
		break;
	case GMTP_CCID3_ST_PROBEBW_DOWN:
		if (drained_with_headroom(c, s))
			enter_state(c, s, GMTP_CCID3_ST_PROBEBW_CRUISE, now_ns);
		break;
	case GMTP_CCID3_ST_PROBEBW_CRUISE:
		if (now_ns >= s->cruise_end_ns)
			enter_state(c, s, GMTP_CCID3_ST_PROBEBW_REFILL, now_ns);
		break;
	case GMTP_CCID3_ST_PROBEBW_REFILL:
		if (s->rounds_in_state >= 1) {
			if ((s->flags & C3_APP_LIM) || (s->flags & C3_IDLE))
				enter_state(c, s, GMTP_CCID3_ST_PROBEBW_CRUISE,
					    now_ns);
			else
				enter_state(c, s, GMTP_CCID3_ST_PROBEBW_UP,
					    now_ns);
		}
		break;
	case GMTP_CCID3_ST_PROBEBW_UP:
		if (loss_over_thresh(c, s) || inflight_over_bound(s) ||
		    (s->rounds_in_state >= 1 && s->full_bw &&
		     s->max_bw < gmtp_cc_mul_q16(s->full_bw, GMTP_CC_Q16_125))) {
			if (s->max_bw > s->full_bw)
				s->full_bw = s->max_bw;
			if ((s->flags & C3_INFL) && s->inflight > s->bound_bytes)
				s->bound_bytes = s->inflight;
			enter_state(c, s, GMTP_CCID3_ST_PROBEBW_DOWN, now_ns);
		}
		break;
	case GMTP_CCID3_ST_PROBERTT:
		if (now_ns >= s->state_ns + CCID3_PROBE_RTT_NS &&
		    s->rounds_in_state >= 1) {
			s->min_rtt_stamp_ns = now_ns;
			if ((s->flags & C3_RTT_INIT))
				gmtp_cc_minmax_reset(&s->rtt_filt, now_ns,
						     s->min_rtt_us);
			enter_state(c, s, GMTP_CCID3_ST_PROBEBW_DOWN, now_ns);
		}
		break;
	default:
		enter_state(c, s, GMTP_CCID3_ST_STARTUP, now_ns);
		break;
	}
}

static void absorb_fb_counts(struct ccid3_tx *s, const struct gmtp_cc_fb *fb)
{
	uint32_t den;

	s->rnd_recv += fb->recv_pkts;
	s->rnd_lost += fb->lost_pkts;
	s->rnd_ce += fb->ce_pkts;
	den = s->rnd_recv + s->rnd_lost;
	s->loss_ppm = ppm_of(s->rnd_lost, den);
	s->ce_ppm = ppm_of(s->rnd_ce, s->rnd_recv);
}

/* ---- ops ---- */

static int ccid3_validate(const struct gmtp_cc_params *p,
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
	if (p->probe_rtt > 1)
		return GMTP_EINVAL;
	if ((p->mask & GMTP_CC_P_BBR_STARTUP) &&
	    (p->bbr_startup_gain_q16 < GMTP_CC_Q16_1 ||
	     p->bbr_startup_gain_q16 > 4u * GMTP_CC_Q16_1))
		return GMTP_EINVAL;
	if ((p->mask & GMTP_CC_P_BBR_LOSS) &&
	    (p->bbr_loss_thresh_ppm == 0 || p->bbr_loss_thresh_ppm > 1000000u))
		return GMTP_EINVAL;
	if ((p->mask & GMTP_CC_P_BBR_BETA) &&
	    (p->bbr_beta_q16 == 0 || p->bbr_beta_q16 >= GMTP_CC_Q16_1))
		return GMTP_EINVAL;
	if ((p->mask & GMTP_CC_P_BBR_HEADROOM) &&
	    p->bbr_headroom_q16 >= GMTP_CC_Q16_1)
		return GMTP_EINVAL;
	if (p->rate_min == 0 && media_rate == 0)
		return GMTP_EINVAL;
	return GMTP_OK;
}

static void ccid3_tx_init(struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	struct ccid3_tx *s = tx(c);
	uint32_t rtt;

	if (!s)
		return;
	gmtp_hal_memset(s, 0, sizeof(*s));
	rtt = c->start_srtt_us ? c->start_srtt_us : 100000u;
	s->rtt_us = rtt;
	s->min_rtt_us = rtt;
	s->max_bw = initial_bw(c, rtt);
	s->full_bw = 0;
	C3_SET(s, C3_RTT_INIT);
	gmtp_cc_minmax_reset(&s->rtt_filt, now_ns, rtt);
	s->min_rtt_stamp_ns = now_ns;
	s->clr = 0xFF;
	C3_SET(s, C3_STARTED);
	s->last_fb_ns = now_ns;
	s->round_start_ns = now_ns;
	s->s_true = ccid3_s_nom(c);
	s->bw_cycle = 1;
	enter_state(c, s, GMTP_CCID3_ST_STARTUP, now_ns);
	recompute_rates(c, s);
	arm_nofb(c, s, now_ns);
}

static void ccid3_rep_init(struct gmtp_cc_ctx *c, unsigned slot, uint64_t now_ns)
{
	struct ccid3_rep *r = rep_priv(c, slot);

	(void)now_ns;
	if (!r)
		return;
	gmtp_hal_memset(r, 0, sizeof(*r));
	r->used = 1;
}

static void take_unicast_sample(struct gmtp_cc_ctx *c, struct ccid3_tx *s,
				const struct gmtp_cc_fb *fb, uint64_t now_ns)
{
	uint32_t rtt = sample_rtt(fb);

	(void)c;
	int app = (fb->flags & GMTP_CC_FB_APP_LIMITED) || (s->flags & C3_APP_LIM);

	note_bw_sample(&s->bw_filt, &s->flags, C3_BW_INIT, s->bw_cycle,
		       fb->recv_rate, app, s->max_bw);
	if (C3_HAS(s, C3_BW_INIT))
		s->max_bw = gmtp_cc_minmax_get(&s->bw_filt);
	if (rtt) {
		uint32_t prev = s->min_rtt_us;

		s->rtt_us = s->rtt_us ? rtt_ewma900(s->rtt_us, rtt) : rtt;
		note_rtt_sample(&s->rtt_filt, &s->flags, C3_RTT_INIT, now_ns, rtt);
		if (C3_HAS(s, C3_RTT_INIT))
			s->min_rtt_us = (uint32_t)gmtp_cc_minmax_get(&s->rtt_filt);
		if (!prev || rtt <= prev)
			s->min_rtt_stamp_ns = now_ns;
	}
	absorb_fb_counts(s, fb);
	s->clr = 0xFF;
}

static void take_slot_sample(struct gmtp_cc_ctx *c, struct ccid3_tx *s,
			     unsigned slot, const struct gmtp_cc_fb *fb,
			     uint64_t now_ns)
{
	struct ccid3_rep *r = rep_priv(c, slot);
	uint32_t rtt = sample_rtt(fb);
	int app = (fb->flags & GMTP_CC_FB_APP_LIMITED) || (s->flags & C3_APP_LIM);
	uint64_t cur = 0;

	if (!r) {
		take_unicast_sample(c, s, fb, now_ns);
		return;
	}
	r->used = 1;
	if (r->bw_init)
		cur = gmtp_cc_minmax_get(&r->bw_filt);
	note_bw_sample(&r->bw_filt, &r->bw_init, 1, s->bw_cycle, fb->recv_rate,
		       app, cur);
	if (rtt)
		note_rtt_sample(&r->rtt_filt, &r->rtt_init, 1, now_ns, rtt);
	r->recv_pkts = fb->recv_pkts;
	r->lost_pkts = fb->lost_pkts;
	r->ce_pkts = fb->ce_pkts;
}

static void aggregate_mcast(struct gmtp_cc_ctx *c, struct ccid3_tx *s,
			    uint64_t now_ns)
{
	unsigned i;
	uint64_t best_bw = UINT64_MAX;
	uint32_t best_rtt = 0xFFFFFFFFu;
	uint32_t max_loss = 0, max_ce = 0;
	uint32_t sum_recv = 0, sum_lost = 0, sum_ce = 0;
	uint8_t clr = 0xFF;
	int any = 0;

	for (i = 0; i < GMTP_CC_MAX_REPORTERS; i++) {
		const struct ccid3_rep *r;
		uint64_t bw;
		uint32_t rtt, den, lp, cp;

		if (!slot_usable(c, i, now_ns))
			continue;
		r = crep_priv(c, i);
		if (!r || !r->used)
			continue;
		any = 1;
		bw = (r->bw_init) ? gmtp_cc_minmax_get(&r->bw_filt) : 0;
		rtt = r->rtt_init ? (uint32_t)gmtp_cc_minmax_get(&r->rtt_filt) : 0;
		if (bw && bw < best_bw) {
			best_bw = bw;
			clr = (uint8_t)i;
		}
		if (rtt && rtt < best_rtt)
			best_rtt = rtt;
		den = r->recv_pkts + r->lost_pkts;
		lp = ppm_of(r->lost_pkts, den);
		cp = ppm_of(r->ce_pkts, r->recv_pkts);
		if (lp > max_loss)
			max_loss = lp;
		if (cp > max_ce)
			max_ce = cp;
		sum_recv += r->recv_pkts;
		sum_lost += r->lost_pkts;
		sum_ce += r->ce_pkts;
	}
	if (!any)
		return;
	if (best_bw != UINT64_MAX)
		s->max_bw = best_bw;
	if (best_rtt != 0xFFFFFFFFu) {
		if (!s->min_rtt_us || best_rtt <= s->min_rtt_us)
			s->min_rtt_stamp_ns = now_ns;
		s->min_rtt_us = best_rtt;
	}
	s->clr = clr;
	s->loss_ppm = max_loss;
	s->ce_ppm = max_ce;
	s->rnd_recv = sum_recv;
	s->rnd_lost = sum_lost;
	s->rnd_ce = sum_ce;
}

static void ccid3_on_feedback(struct gmtp_cc_ctx *c, const struct gmtp_cc_fb *fb,
			      uint64_t now_ns)
{
	struct ccid3_tx *s = tx(c);

	if (!s || !fb)
		return;
	if (fb->flags & GMTP_CC_FB_LEGACY)
		return;
	update_inflight(s, fb);

	if (c->leg == GMTP_CC_LEG_MCAST &&
	    fb->reporter < GMTP_CC_MAX_REPORTERS) {
		take_slot_sample(c, s, fb->reporter, fb, now_ns);
		aggregate_mcast(c, s, now_ns);
	} else {
		take_unicast_sample(c, s, fb, now_ns);
	}

	if ((s->flags & C3_APP_LIM) && ccid3_passive(c))
		s->min_rtt_stamp_ns = now_ns;

	maybe_end_round(c, s, now_ns);
	maybe_probe_rtt(c, s, now_ns);
	advance_machine(c, s, now_ns);
	if (C3_HAS(s, C3_ROUND))
		clear_round_counts(s);
	C3_CLR(s, C3_ROUND);
	recompute_rates(c, s);
	s->last_fb_ns = now_ns;
	C3_CLR(s, C3_APP_LIM);
	arm_nofb(c, s, now_ns);
}

static void ccid3_on_nofeedback(struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	struct ccid3_tx *s = tx(c);

	if (!s || !(s->flags & C3_STARTED))
		return;
	if (now_ns < s->nofb_due_ns)
		return;
	C3_SET(s, C3_IDLE);
	if (ccid3_passive(c))
		s->min_rtt_stamp_ns = now_ns;
	maybe_probe_rtt(c, s, now_ns);
	advance_machine(c, s, now_ns);
	recompute_rates(c, s);
	arm_nofb(c, s, now_ns);
}

static void ccid3_on_sent(struct gmtp_cc_ctx *c, uint32_t bytes, bool app_limited,
			  uint64_t now_ns)
{
	struct ccid3_tx *s = tx(c);

	(void)now_ns;
	if (!s)
		return;
	s->sent_since_fb += bytes;
	s->s_bytes += bytes;
	s->s_pkts++;
	if (s->s_pkts)
		s->s_true = (uint32_t)gmtp_cc_div64(s->s_bytes, s->s_pkts);
	if (app_limited) {
		C3_SET(s, C3_APP_LIM);
		C3_SET(s, C3_IDLE);
	} else {
		C3_CLR(s, C3_IDLE);
	}
}

static uint64_t ccid3_rep_rate(const struct gmtp_cc_ctx *c)
{
	const struct ccid3_tx *s = ctx_tx(c);

	return s ? advertised_of(c, s) : 0;
}

static uint64_t ccid3_pacing(const struct gmtp_cc_ctx *c)
{
	const struct ccid3_tx *s = ctx_tx(c);

	return s ? s->pacing : 0;
}

static uint64_t ccid3_next_timer(const struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	const struct ccid3_tx *s = ctx_tx(c);
	uint64_t due, cand;

	if (!s)
		return now_ns + 1000000000ull;
	due = s->nofb_due_ns;
	if (s->state == GMTP_CCID3_ST_PROBEBW_CRUISE && s->cruise_end_ns) {
		cand = s->cruise_end_ns;
		if (!due || cand < due)
			due = cand;
	}
	if (s->state == GMTP_CCID3_ST_PROBERTT) {
		cand = s->state_ns + CCID3_PROBE_RTT_NS;
		if (!due || cand < due)
			due = cand;
	}
	return due > now_ns ? due : now_ns;
}

/* ---- RX half (shared FEEDBACK / legacy transm_r path of CCIDs 1-4) ---- */

static void ccid3_rx_init(struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	struct ccid3_rx *s = rx(c);

	if (!s)
		return;
	gmtp_hal_memset(s, 0, sizeof(*s));
	s->last_fb_ns = now_ns;
	s->rtt_us = c->start_srtt_us ? c->start_srtt_us : 0;
	s->s_true = ccid3_s_nom(c);
}

static void update_rx_rtt(struct ccid3_rx *s, uint32_t tstamp_ms, uint64_t now_ns)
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

static void note_loss_event(struct ccid3_rx *s, uint32_t lost, uint64_t now_ns)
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

static void ccid3_on_data(struct gmtp_cc_ctx *c, uint32_t seq, uint32_t tstamp_ms,
			  uint32_t bytes, uint8_t ecn, uint64_t now_ns)
{
	struct ccid3_rx *s = rx(c);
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
		for (;;) {
			unsigned i, found = CCID3_NDUPACK;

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
	if (s->n_ooo < CCID3_NDUPACK) {
		s->ooo[s->n_ooo] = seq;
		s->n_ooo++;
	} else if (seq_gt(seq, s->ooo[0])) {
		s->ooo[0] = seq;
	}
	if (s->n_ooo >= CCID3_NDUPACK) {
		gap = seq - (s->ack_seq + 1u);
		if (gap > 0 && gap < 1000000u)
			note_loss_event(s, gap, now_ns);
		s->ack_seq = seq;
		s->n_ooo = 0;
	}
}

static bool ccid3_fb_due(const struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	const struct ccid3_rx *s = ctx_rx(c);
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

static uint32_t rx_legacy(const struct gmtp_cc_ctx *c, const struct ccid3_rx *s)
{
	uint64_t x_eq, lim, out;
	uint32_t rtt, st;

	if (s->pkts == 0 && s->x_recv == 0 && s->last_legacy == 0 &&
	    s->last_interval_us == 0)
		return 0;
	rtt = s->rtt_us ? s->rtt_us : 1000;
	st = s->s_true ? s->s_true : ccid3_s_nom(c);
	lim = s->x_recv > (UINT64_MAX >> 1) ? UINT64_MAX : s->x_recv * 2ull;
	if (s->p_ppm == 0 || !s->seen_loss)
		out = lim;
	else {
		x_eq = gmtp_ccid1_calc_x_sp(ccid3_s_nom(c), rtt, s->p_ppm, st,
					    60u);
		out = x_eq < lim ? x_eq : lim;
	}
	(void)c;
	return sat_u32_rate(out);
}

static void ccid3_build_fb(struct gmtp_cc_ctx *c, struct gmtp_cc_fb *out,
			   uint64_t now_ns)
{
	struct ccid3_rx *s = rx(c);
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
	out->ccid = GMTP_CCID_BBR;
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

static uint32_t ccid3_legacy_rate(const struct gmtp_cc_ctx *c)
{
	const struct ccid3_rx *s = ctx_rx(c);

	return s ? s->last_legacy : 0;
}

static void ccid3_get_metrics(const struct gmtp_cc_ctx *c,
			      struct gmtp_cc_metrics *m)
{
	if (!m)
		return;
	gmtp_hal_memset(m, 0, sizeof(*m));
	m->ccid = GMTP_CCID_BBR;
	if (c->params && c->params->min_interval_us)
		m->flags |= GMTP_CC_MET_F_MIN_INTERVAL;
	if (ccid3_passive(c))
		m->flags |= GMTP_CC_MET_F_PROBE_RTT;
	if (c->role == GMTP_CC_ROLE_TX) {
		const struct ccid3_tx *s = ctx_tx(c);

		if (s) {
			m->allowed_rate = advertised_of(c, s);
			m->pacing_rate = s->pacing;
			m->recv_rate = s->last_recv_rate;
			m->srtt_us = s->rtt_us;
			m->min_rtt_us = s->min_rtt_us;
			m->loss_ppm = s->loss_ppm;
			m->ce_ppm = s->ce_ppm;
			m->n_cong_events = s->n_cong;
			m->state = s->state;
			m->limiting_reporter = s->clr == 0xFF ? 0 : s->clr;
			if (s->state == GMTP_CCID3_ST_PROBERTT)
				m->flags |= GMTP_CC_MET_F_PROBE_RTT;
		}
	} else {
		const struct ccid3_rx *s = ctx_rx(c);

		if (s) {
			m->allowed_rate = s->last_legacy;
			m->recv_rate = s->x_recv;
			m->srtt_us = s->rtt_us;
			m->loss_ppm = s->p_ppm;
			m->state = s->seen_loss ? 2 : 1;
		}
	}
}

const struct gmtp_cc_ops gmtp_ccid3_ops = {
	.version = GMTP_CC_OPS_VERSION,
	.size = (uint16_t)sizeof(struct gmtp_cc_ops),
	.ccid = GMTP_CCID_BBR,
	.flags = GMTP_CC_OPS_F_MCAST_OK,
	.name = "bbr",
	.tx_priv_size = (uint32_t)sizeof(struct ccid3_tx),
	.rep_priv_size = (uint32_t)sizeof(struct ccid3_rep),
	.rx_priv_size = (uint32_t)sizeof(struct ccid3_rx),
	.validate_params = ccid3_validate,
	.tx_init = ccid3_tx_init,
	.rep_init = ccid3_rep_init,
	.on_feedback = ccid3_on_feedback,
	.on_nofeedback = ccid3_on_nofeedback,
	.on_sent = ccid3_on_sent,
	.rep_rate = ccid3_rep_rate,
	.pacing_rate = ccid3_pacing,
	.next_timer_ns = ccid3_next_timer,
	.rx_init = ccid3_rx_init,
	.on_data = ccid3_on_data,
	.fb_due = ccid3_fb_due,
	.build_fb = ccid3_build_fb,
	.legacy_rate = ccid3_legacy_rate,
	.get_metrics = ccid3_get_metrics
};
