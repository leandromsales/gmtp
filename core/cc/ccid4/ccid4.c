/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * ccid4.c - CCID-4 (`lowlat`): NADA rate law, GCC loss bound and
 * experimental L4S response (#142, docs/spec/congestion-control-ccid.md
 * Sections 5.5, 8.2.2, 9.2 and 9.4).
 *
 * Composite of NADA (RFC 8698), the GCC loss-based bound, LEDBAT base
 * delay (RFC 6817) and the L4S response of DCTCP / SCReAMv2 (RFC 9331
 * Section 4.3). All arithmetic is fixed-point (Section 4.5): no
 * floating point, no 128-bit type, no 64-bit / or % except through
 * gmtp_cc_div64() / gmtp_cc_muldiv64() / gmtp_cc_smuldiv64().
 */
#include "gmtp/cc.h"

#define CCID4_S_NOM		1460u
#define CCID4_T_MBI_S		64u
#define CCID4_NDUPACK		3u
#define CCID4_QTH_US		50000u
#define CCID4_QEPS_US		10000u
#define CCID4_QDET_US		5000u
#define CCID4_QBOUND_US		50000u
#define CCID4_XREF_US		10000u
#define CCID4_DELTA_US		100000u
#define CCID4_DFILT_US		120000u
#define CCID4_LOGWIN_US		500000u
#define CCID4_TAU_US		500000u
#define CCID4_DMARK_US		2000u
#define CCID4_DLOSS_US		10000u
#define CCID4_PMRREF_PPM	10000u
#define CCID4_PLRREF_PPM	10000u
#define CCID4_L4S_FLOOR_US	10000u
#define CCID4_MULTILOSS		7u
#define CCID4_BASE_HIST		10u
#define CCID4_DFILT_BINS	12u
#define CCID4_DFILT_BIN_NS	10000000ull
#define CCID4_LOG_BINS		20u
#define CCID4_LOG_BIN_NS	25000000ull
#define CCID4_DET_BINS		8u
#define CCID4_DET_BIN_NS	250000000ull
#define CCID4_DET_WIN_NS	2000000000ull
#define CCID4_DET_MIN_CE	8u
#define CCID4_MINUTE_NS		60000000000ull
#define CCID4_MS_NS		1000000ull

/* ---- private state ---- */

struct ccid4_det {
	uint16_t n_ce[CCID4_DET_BINS];
	uint16_t n_ce_high[CCID4_DET_BINS];
	uint64_t start_ns;
};

struct ccid4_tx {
	uint64_t r_ref;
	uint64_t a_s;
	uint64_t pacing;
	uint64_t r_recv;
	uint64_t last_fb_ns;
	uint64_t nofb_due_ns;
	uint64_t last_l4s_ns;
	uint64_t last_loss_ns;
	uint32_t rtt_us;
	uint32_t x_curr;
	uint32_t x_prev;
	uint32_t qdelay_us;
	uint32_t p_ppm;
	uint32_t ce_ppm;
	uint32_t alpha_q16;
	uint32_t n_fb;
	uint32_t n_cong;
	int32_t  owd_trend;
	uint8_t  rmode;
	uint8_t  classic;
	uint8_t  have_x;
	uint8_t  clr;
	struct ccid4_det det;
};

struct ccid4_rep {
	struct ccid4_det det;
	uint8_t used;
	uint8_t pad[7];
};

struct ccid4_rx {
	int32_t  base_hist[CCID4_BASE_HIST];
	int32_t  cur_min;
	uint64_t minute_start_ns;
	uint8_t  n_hist;
	uint8_t  base_init;
	uint32_t dfilt_min[CCID4_DFILT_BINS];
	uint64_t dfilt_start_ns;
	uint16_t log_recv[CCID4_LOG_BINS];
	uint16_t log_lost[CCID4_LOG_BINS];
	uint16_t log_ce[CCID4_LOG_BINS];
	uint16_t log_ect[CCID4_LOG_BINS];
	uint8_t  log_any_loss[CCID4_LOG_BINS];
	uint8_t  log_any_high[CCID4_LOG_BINS];
	uint64_t log_start_ns;
	uint32_t ack_seq;
	uint32_t ooo[CCID4_NDUPACK];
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
	uint32_t ect_pkts;
	uint32_t rtt_us;
	uint32_t last_tstamp_ms;
	uint32_t last_legacy;
	uint32_t last_interval_us;
	uint32_t p_loss_ppm;
	uint32_t p_mark_ppm;
	uint32_t s_true;
	uint32_t s_bytes;
	uint32_t s_pkts;
	uint32_t pkts_since_loss;
	uint32_t loss_int;
	uint32_t events;
	uint32_t qdelay_us;
	uint32_t qdelay_raw_us;
	uint32_t x_curr;
	uint32_t last_qdelay;
	int32_t  owd_trend;
	uint8_t  rmode;
};

GMTP_HAL_STATIC_ASSERT(sizeof(struct ccid4_tx) <= GMTP_CC_TX_PRIV_MAX,
		       "ccid4_tx must fit in tx_priv");
GMTP_HAL_STATIC_ASSERT(sizeof(struct ccid4_rep) <= GMTP_CC_REP_PRIV_MAX,
		       "ccid4_rep must fit in rep_priv");
GMTP_HAL_STATIC_ASSERT(sizeof(struct ccid4_rx) <= GMTP_CC_RX_PRIV_MAX,
		       "ccid4_rx must fit in rx_priv");

static struct ccid4_tx *tx(struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (struct ccid4_tx *)c->priv : 0;
}

static const struct ccid4_tx *ctx_tx(const struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (const struct ccid4_tx *)c->priv : 0;
}

static struct ccid4_rx *rx(struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (struct ccid4_rx *)c->priv : 0;
}

static const struct ccid4_rx *ctx_rx(const struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (const struct ccid4_rx *)c->priv : 0;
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

static struct ccid4_rep *rep_priv(struct gmtp_cc_ctx *c, unsigned slot)
{
	struct gmtp_cc_leg_state *l = leg_of(c);

	if (!l || slot >= GMTP_CC_MAX_REPORTERS)
		return 0;
	return (struct ccid4_rep *)(l->rep_priv + slot * GMTP_CC_REP_PRIV_MAX);
}


static uint16_t ccid4_s_nom(const struct gmtp_cc_ctx *c)
{
	if (c->params && c->params->s_nominal)
		return (uint16_t)c->params->s_nominal;
	if (c->mss)
		return c->mss;
	return (uint16_t)CCID4_S_NOM;
}


static uint32_t ccid4_xref(const struct gmtp_cc_ctx *c)
{
	if (c->params && c->params->nada_xref_us)
		return c->params->nada_xref_us;
	return CCID4_XREF_US;
}

static uint32_t ccid4_qth(const struct gmtp_cc_ctx *c)
{
	if (c->params && c->params->nada_qth_us)
		return c->params->nada_qth_us;
	return CCID4_QTH_US;
}

static uint8_t ccid4_ecn(const struct gmtp_cc_ctx *c)
{
	return c->params ? c->params->ecn : 0;
}

static uint64_t ccid4_floor(const struct gmtp_cc_ctx *c)
{
	if (c->params && c->params->rate_min)
		return c->params->rate_min;
	if (c->media_rate)
		return gmtp_cc_div64(c->media_rate, 4);
	return 0;
}

static uint64_t sat_mul_u64(uint64_t a, uint32_t k)
{
	if (!k)
		return 0;
	if (a > UINT64_MAX / k)
		return UINT64_MAX;
	return a * k;
}

static uint64_t ccid4_rmax(const struct gmtp_cc_ctx *c)
{
	if (c->params && c->params->rate_max)
		return c->params->rate_max;
	if (c->max_tx_rate)
		return c->max_tx_rate;
	if (c->media_rate)
		return sat_mul_u64(c->media_rate, 4);
	return 0;
}

static uint32_t sat_u32_rate(uint64_t x)
{
	if (x == 0)
		return 0;
	if (x >= 0xFFFFFFFFull)
		return 0xFFFFFFFEu;
	return (uint32_t)x;
}

static uint64_t clip_range(uint64_t x, uint64_t lo, uint64_t hi)
{
	if (lo && x < lo)
		x = lo;
	if (hi && x > hi)
		x = hi;
	return x;
}

static uint32_t rtt_ewma900(uint32_t avg, uint32_t sample)
{
	if (!avg)
		return sample;
	return (uint32_t)((avg * 7ull + sample) / 8ull);
}

static uint32_t sample_rtt(const struct gmtp_cc_fb *fb)
{
	uint32_t rtt = fb->rtt_us;

	if ((fb->flags & GMTP_CC_FB_ELAPSED_VALID) && fb->elapsed_us &&
	    rtt > fb->elapsed_us)
		rtt -= fb->elapsed_us;
	return rtt ? rtt : 1u;
}

static uint32_t ppm_of(uint32_t num, uint32_t den)
{
	if (!den)
		return 0;
	return (uint32_t)gmtp_cc_muldiv64(num, 1000000u, den);
}

static uint64_t allowed_of(const struct ccid4_tx *s)
{
	uint64_t x = s->r_ref;

	if (s->a_s && x > s->a_s)
		x = s->a_s;
	return x;
}

uint64_t gmtp_ccid4_r_ref(const struct gmtp_cc_ctx *c)
{
	const struct ccid4_tx *s = ctx_tx(c);

	return s ? s->r_ref : 0;
}

uint64_t gmtp_ccid4_a_s(const struct gmtp_cc_ctx *c)
{
	const struct ccid4_tx *s = ctx_tx(c);

	return s ? s->a_s : 0;
}

uint32_t gmtp_ccid4_alpha_q16(const struct gmtp_cc_ctx *c)
{
	const struct ccid4_tx *s = ctx_tx(c);

	return s ? s->alpha_q16 : 0;
}

uint8_t gmtp_ccid4_classic_detected(const struct gmtp_cc_ctx *c)
{
	const struct ccid4_tx *s = ctx_tx(c);

	return s ? s->classic : 0;
}

uint8_t gmtp_ccid4_rmode(const struct gmtp_cc_ctx *c)
{
	if (!c)
		return 0;
	if (c->role == GMTP_CC_ROLE_TX) {
		const struct ccid4_tx *s = ctx_tx(c);

		return s ? s->rmode : 0;
	}
	{
		const struct ccid4_rx *s = ctx_rx(c);

		return s ? s->rmode : 0;
	}
}

uint32_t gmtp_ccid4_x_curr(const struct gmtp_cc_ctx *c)
{
	if (!c)
		return 0;
	if (c->role == GMTP_CC_ROLE_TX) {
		const struct ccid4_tx *s = ctx_tx(c);

		return s ? s->x_curr : 0;
	}
	{
		const struct ccid4_rx *s = ctx_rx(c);

		return s ? s->x_curr : 0;
	}
}

uint32_t gmtp_ccid4_qdelay_us(const struct gmtp_cc_ctx *c)
{
	if (!c)
		return 0;
	if (c->role == GMTP_CC_ROLE_TX) {
		const struct ccid4_tx *s = ctx_tx(c);

		return s ? s->qdelay_us : 0;
	}
	{
		const struct ccid4_rx *s = ctx_rx(c);

		return s ? s->qdelay_raw_us : 0;
	}
}

static void arm_nofb(struct gmtp_cc_ctx *c, struct ccid4_tx *s, uint64_t now_ns)
{
	uint64_t rtt = s->rtt_us ? s->rtt_us : 100000u;
	uint64_t iv = rtt * 4ull * 1000ull;

	if (iv < 200000000ull)
		iv = 200000000ull;
	s->nofb_due_ns = now_ns + iv;
	(void)c;
}

static int ccid4_validate(const struct gmtp_cc_params *p,
			  uint64_t media_rate, uint64_t max_tx_rate)
{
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
	if ((p->mask & GMTP_CC_P_NADA_XREF) &&
	    (p->nada_xref_us == 0 || p->nada_xref_us > 1000000u))
		return GMTP_EINVAL;
	if ((p->mask & GMTP_CC_P_NADA_QTH) &&
	    (p->nada_qth_us == 0 || p->nada_qth_us > 1000000u))
		return GMTP_EINVAL;
	if (p->rate_min == 0 && media_rate == 0)
		return GMTP_EINVAL;
	if (!p->rate_max && !max_tx_rate && !media_rate)
		return GMTP_EINVAL;
	if (p->rate_max && p->rate_min && p->rate_max <= p->rate_min)
		return GMTP_EINVAL;
	return GMTP_OK;
}

static void ccid4_tx_init(struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	struct ccid4_tx *s = tx(c);
	uint64_t rmin, rmax;

	if (!s)
		return;
	gmtp_hal_memset(s, 0, sizeof(*s));
	rmin = ccid4_floor(c);
	rmax = ccid4_rmax(c);
	s->rtt_us = c->start_srtt_us ? c->start_srtt_us : 100000u;
	s->r_ref = c->start_rate ? c->start_rate : rmin;
	s->r_ref = clip_range(s->r_ref, rmin, rmax);
	s->a_s = rmax ? rmax : s->r_ref;
	s->pacing = s->r_ref;
	s->clr = 0xFF;
	s->last_fb_ns = now_ns;
	arm_nofb(c, s, now_ns);
}

static void ccid4_rep_init(struct gmtp_cc_ctx *c, unsigned slot, uint64_t now_ns)
{
	struct ccid4_rep *r = rep_priv(c, slot);

	(void)now_ns;
	if (!r)
		return;
	gmtp_hal_memset(r, 0, sizeof(*r));
	r->used = 1;
}

static void det_shift(struct ccid4_det *d, uint64_t now_ns)
{
	unsigned i;

	if (!d->start_ns) {
		d->start_ns = now_ns;
		return;
	}
	if (now_ns < d->start_ns)
		d->start_ns = now_ns;
	if (now_ns - d->start_ns >= CCID4_DET_WIN_NS + CCID4_DET_BIN_NS * (CCID4_DET_BINS - 1u)) {
		gmtp_hal_memset(d->n_ce, 0, sizeof(d->n_ce));
		gmtp_hal_memset(d->n_ce_high, 0, sizeof(d->n_ce_high));
		d->start_ns = now_ns;
		return;
	}
	while (now_ns - d->start_ns >= CCID4_DET_WIN_NS) {
		for (i = 0; i + 1 < CCID4_DET_BINS; i++) {
			d->n_ce[i] = d->n_ce[i + 1];
			d->n_ce_high[i] = d->n_ce_high[i + 1];
		}
		d->n_ce[CCID4_DET_BINS - 1u] = 0;
		d->n_ce_high[CCID4_DET_BINS - 1u] = 0;
		d->start_ns += CCID4_DET_BIN_NS;
	}
}

static void det_note(struct ccid4_det *d, int ce, int high, uint64_t now_ns)
{
	uint64_t off;
	unsigned idx;

	det_shift(d, now_ns);
	off = now_ns - d->start_ns;
	idx = (unsigned)gmtp_cc_div64(off, CCID4_DET_BIN_NS);
	if (idx >= CCID4_DET_BINS)
		idx = CCID4_DET_BINS - 1u;
	if (ce) {
		if (d->n_ce[idx] < 0xFFFFu)
			d->n_ce[idx]++;
		if (high && d->n_ce_high[idx] < 0xFFFFu)
			d->n_ce_high[idx]++;
	}
}

static int det_fired(const struct ccid4_det *d)
{
	unsigned i;
	uint32_t n_ce = 0, n_high = 0;

	for (i = 0; i < CCID4_DET_BINS; i++) {
		n_ce += d->n_ce[i];
		n_high += d->n_ce_high[i];
	}
	if (n_ce < CCID4_DET_MIN_CE)
		return 0;
	/* >= 80 % of CE feedbacks also had d_queue >= QDET. */
	return n_high * 5u >= n_ce * 4u;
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

static uint64_t nada_ramp(uint64_t r_ref, uint64_t r_recv, uint32_t rtt_us)
{
	uint32_t denom, gamma_q16;
	uint64_t boosted;

	denom = rtt_us + CCID4_DELTA_US + CCID4_DFILT_US;
	if (!denom)
		denom = 1;
	gamma_q16 = (uint32_t)gmtp_cc_muldiv64(CCID4_QBOUND_US, GMTP_CC_Q16_1,
					       denom);
	if (gamma_q16 > GMTP_CC_Q16_05)
		gamma_q16 = GMTP_CC_Q16_05;
	boosted = r_recv + gmtp_cc_mul_q16(r_recv, gamma_q16);
	return boosted > r_ref ? boosted : r_ref;
}

static uint64_t nada_gradual(uint64_t r_ref, uint32_t x_curr, uint32_t x_prev,
			     uint64_t rmax, uint32_t xref, uint32_t delta_us)
{
	int64_t r, x_off, x_diff, term1, term2, t;
	uint32_t tau = CCID4_TAU_US;

	if (!r_ref)
		return r_ref;
	if (r_ref > (uint64_t)INT64_MAX)
		r = INT64_MAX;
	else
		r = (int64_t)r_ref;
	/* x_offset = x_curr - PRIO * XREF * RMAX / r_ref, PRIO = 1. */
	if (rmax && r_ref) {
		uint64_t scaled = gmtp_cc_div64(sat_mul_u64(rmax, xref),
						r_ref);
		if (scaled > 0xFFFFFFFFull)
			scaled = 0xFFFFFFFFull;
		x_off = (int64_t)x_curr - (int64_t)scaled;
	} else {
		x_off = (int64_t)x_curr;
	}
	x_diff = (int64_t)x_curr - (int64_t)x_prev;
	if (!delta_us)
		delta_us = 1;
	/*
	 * term1 = KAPPA * (delta/TAU) * (x_offset/TAU) * r_ref
	 *       = (r_ref * delta / TAU) * x_offset / TAU * 1/2
	 * term2 = KAPPA * ETA * (x_diff/TAU) * r_ref
	 *       = r_ref * x_diff / TAU		(KAPPA=0.5, ETA=2)
	 */
	t = gmtp_cc_smuldiv64(r, delta_us, tau);
	term1 = gmtp_cc_smuldiv64(t, 1u, 2u);
	if (x_off >= 0)
		term1 = gmtp_cc_smuldiv64(term1, (uint32_t)x_off, tau);
	else {
		term1 = gmtp_cc_smuldiv64(term1, (uint32_t)(-x_off), tau);
		term1 = -term1;
	}
	if (x_diff >= 0)
		term2 = gmtp_cc_smuldiv64(r, (uint32_t)x_diff, tau);
	else
		term2 = -gmtp_cc_smuldiv64(r, (uint32_t)(-x_diff), tau);
	r = r - term1 - term2;
	if (r < 0)
		return 0;
	return (uint64_t)r;
}

static void gcc_update(struct ccid4_tx *s, uint32_t p_ppm, uint64_t rmin,
		       uint64_t rmax)
{
	uint64_t cap, as = s->a_s;

	if (p_ppm > 100000u) {
		/* A_s *= (1 - 0.5 * p) */
		uint32_t keep = 1000000u - (p_ppm >> 1);

		as = gmtp_cc_muldiv64(as, keep, 1000000u);
	} else if (p_ppm < 20000u) {
		as = gmtp_cc_mul_q16(as, GMTP_CC_Q16_105);
	}
	cap = rmax;
	if (s->r_recv) {
		uint64_t r15 = gmtp_cc_mul_q16(s->r_recv, GMTP_CC_Q16_15);

		if (!cap || r15 < cap)
			cap = r15;
	}
	s->a_s = clip_range(as, rmin, cap);
}

static int once_per_rtt(uint64_t now_ns, uint64_t *last_ns, uint32_t rtt_us)
{
	uint64_t iv = (uint64_t)(rtt_us ? rtt_us : 1000u) * 1000ull;

	if (*last_ns && now_ns - *last_ns < iv)
		return 0;
	*last_ns = now_ns;
	return 1;
}

static void apply_l4s_and_loss(struct gmtp_cc_ctx *c, struct ccid4_tx *s,
			       const struct gmtp_cc_fb *fb, uint64_t now_ns)
{
	uint8_t ecn = ccid4_ecn(c);
	uint32_t rtt = s->rtt_us ? s->rtt_us : 1000u;

	if (ecn != 2)
		return;
	if (fb->recv_pkts) {
		uint32_t f_q16 = (uint32_t)gmtp_cc_muldiv64(fb->ce_pkts,
							    GMTP_CC_Q16_1,
							    fb->recv_pkts);

		s->alpha_q16 = (uint32_t)gmtp_cc_ewma_q16(s->alpha_q16, f_q16,
							  GMTP_CC_Q16_G);
	}
	if (fb->ce_pkts) {
		if (s->classic) {
			if (once_per_rtt(now_ns, &s->last_l4s_ns, rtt)) {
				s->r_ref = gmtp_cc_mul_q16(s->r_ref,
							   GMTP_CC_Q16_BETA);
				s->n_cong++;
			}
		} else if (once_per_rtt(now_ns, &s->last_l4s_ns, rtt)) {
			uint32_t fac = GMTP_CC_Q16_1 - (s->alpha_q16 >> 1);

			s->r_ref = gmtp_cc_mul_q16(s->r_ref, fac);
			s->n_cong++;
		}
	}
	if ((fb->flags & GMTP_CC_FB_NEW_LOSS) &&
	    once_per_rtt(now_ns, &s->last_loss_ns, rtt)) {
		s->r_ref = gmtp_cc_mul_q16(s->r_ref, GMTP_CC_Q16_BETA);
		s->n_cong++;
	}
}

static void recompute_rates(struct gmtp_cc_ctx *c, struct ccid4_tx *s)
{
	uint64_t rmin = ccid4_floor(c);
	uint64_t rmax = ccid4_rmax(c);

	s->r_ref = clip_range(s->r_ref, rmin, rmax);
	s->pacing = clip_range(allowed_of(s), rmin, rmax);
}

static void apply_nada(struct gmtp_cc_ctx *c, struct ccid4_tx *s,
		       uint32_t x_curr, uint8_t rmode, uint64_t r_recv,
		       uint32_t rtt_us, uint32_t delta_us)
{
	s->rmode = rmode;
	s->x_curr = x_curr;
	s->r_recv = r_recv;
	if (rtt_us)
		s->rtt_us = rtt_ewma900(s->rtt_us, rtt_us);
	if (rmode == 0)
		s->r_ref = nada_ramp(s->r_ref, r_recv, s->rtt_us);
	else {
		if (!s->have_x)
			s->x_prev = x_curr;
		s->r_ref = nada_gradual(s->r_ref, x_curr, s->x_prev,
					ccid4_rmax(c), ccid4_xref(c),
					delta_us);
		s->x_prev = x_curr;
		s->have_x = 1;
	}
}

static void take_sample(struct gmtp_cc_ctx *c, struct ccid4_tx *s,
			const struct gmtp_cc_fb *fb, uint64_t now_ns)
{
	uint32_t x, delta, rtt;
	uint8_t rmode;

	rtt = sample_rtt(fb);
	delta = fb->interval_us ? fb->interval_us : 1u;
	x = (fb->flags & GMTP_CC_FB_NADA_X) ? fb->qdelay_us : 0;
	rmode = (fb->flags & GMTP_CC_FB_RMODE) ? 1 : 0;
	s->qdelay_us = fb->qdelay_raw_us;
	s->owd_trend = fb->owd_trend;
	s->p_ppm = fb->loss_event_rate_ppm;
	if (fb->recv_pkts)
		s->ce_ppm = ppm_of(fb->ce_pkts, fb->recv_pkts);
	apply_nada(c, s, x, rmode, fb->recv_rate, rtt, delta);
	apply_l4s_and_loss(c, s, fb, now_ns);
	gcc_update(s, s->p_ppm, ccid4_floor(c), ccid4_rmax(c));
	recompute_rates(c, s);
	s->n_fb++;
	(void)now_ns;
}

static void note_detector(struct gmtp_cc_ctx *c, struct ccid4_det *d,
			  const struct gmtp_cc_fb *fb, uint64_t now_ns,
			  struct ccid4_tx *s)
{
	int ce, high;

	if (ccid4_ecn(c) != 2 || s->classic)
		return;
	ce = fb->ce_pkts > 0;
	high = fb->qdelay_raw_us >= CCID4_QDET_US;
	det_note(d, ce, high, now_ns);
	if (det_fired(d))
		s->classic = 1;
}

static void aggregate_mcast(struct gmtp_cc_ctx *c, struct ccid4_tx *s,
			    uint64_t now_ns)
{
	const struct gmtp_cc_leg_state *l = cleg_of(c);
	unsigned i, best = 0xFF;
	uint32_t best_x = 0, max_p = 0;
	int any = 0;

	if (!l)
		return;
	for (i = 0; i < GMTP_CC_MAX_REPORTERS; i++) {
		struct ccid4_rep *rp;
		const struct gmtp_cc_fb *sm;

		if (!slot_usable(c, i, now_ns))
			continue;
		sm = &l->slots[i].last;
		rp = rep_priv(c, i);
		if (rp)
			note_detector(c, &rp->det, sm, now_ns, s);
		if (sm->loss_event_rate_ppm > max_p)
			max_p = sm->loss_event_rate_ppm;
		if ((sm->flags & GMTP_CC_FB_NADA_X) &&
		    (best == 0xFF || sm->qdelay_us >= best_x)) {
			best_x = sm->qdelay_us;
			best = (uint8_t)i;
			any = 1;
		}
	}
	s->clr = (uint8_t)best;
	if (!any)
		return;
	{
		struct gmtp_cc_fb tmp = l->slots[best].last;

		/* Loss bound uses the maximum p over usable reporters. */
		tmp.loss_event_rate_ppm = max_p;
		take_sample(c, s, &tmp, now_ns);
	}
	s->p_ppm = max_p;
}

static void ccid4_on_feedback(struct gmtp_cc_ctx *c, const struct gmtp_cc_fb *fb,
			      uint64_t now_ns)
{
	struct ccid4_tx *s = tx(c);

	if (!s || !fb)
		return;
	if (fb->flags & GMTP_CC_FB_LEGACY)
		return;
	if (c->leg == GMTP_CC_LEG_MCAST &&
	    fb->reporter < GMTP_CC_MAX_REPORTERS) {
		aggregate_mcast(c, s, now_ns);
	} else {
		note_detector(c, &s->det, fb, now_ns, s);
		take_sample(c, s, fb, now_ns);
	}
	s->last_fb_ns = now_ns;
	arm_nofb(c, s, now_ns);
}

static void ccid4_on_nofeedback(struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	struct ccid4_tx *s = tx(c);

	if (!s)
		return;
	if (now_ns < s->nofb_due_ns)
		return;
	/* Hold the last rate; do not grow without feedback. */
	recompute_rates(c, s);
	arm_nofb(c, s, now_ns);
}

static void ccid4_on_sent(struct gmtp_cc_ctx *c, uint32_t bytes, bool app_limited,
			  uint64_t now_ns)
{
	(void)c;
	(void)bytes;
	(void)app_limited;
	(void)now_ns;
}

static uint64_t ccid4_rep_rate(const struct gmtp_cc_ctx *c)
{
	const struct ccid4_tx *s = ctx_tx(c);

	return s ? allowed_of(s) : 0;
}

static uint64_t ccid4_pacing(const struct gmtp_cc_ctx *c)
{
	const struct ccid4_tx *s = ctx_tx(c);

	return s ? s->pacing : 0;
}

static uint64_t ccid4_next_timer(const struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	const struct ccid4_tx *s = ctx_tx(c);

	if (!s || !s->nofb_due_ns)
		return now_ns;
	return s->nofb_due_ns > now_ns ? s->nofb_due_ns : now_ns;
}

/* ---- RX half ---- */

static void dfilt_reset(struct ccid4_rx *s)
{
	unsigned i;

	for (i = 0; i < CCID4_DFILT_BINS; i++)
		s->dfilt_min[i] = UINT32_MAX;
	s->dfilt_start_ns = 0;
}

static void log_reset(struct ccid4_rx *s)
{
	gmtp_hal_memset(s->log_recv, 0, sizeof(s->log_recv));
	gmtp_hal_memset(s->log_lost, 0, sizeof(s->log_lost));
	gmtp_hal_memset(s->log_ce, 0, sizeof(s->log_ce));
	gmtp_hal_memset(s->log_ect, 0, sizeof(s->log_ect));
	gmtp_hal_memset(s->log_any_loss, 0, sizeof(s->log_any_loss));
	gmtp_hal_memset(s->log_any_high, 0, sizeof(s->log_any_high));
	s->log_start_ns = 0;
}

static void shift_u32(uint32_t *v, unsigned n, uint32_t fill)
{
	unsigned i;

	for (i = 0; i + 1 < n; i++)
		v[i] = v[i + 1];
	v[n - 1u] = fill;
}

static void shift_u16(uint16_t *v, unsigned n)
{
	unsigned i;

	for (i = 0; i + 1 < n; i++)
		v[i] = v[i + 1];
	v[n - 1u] = 0;
}

static void shift_u8(uint8_t *v, unsigned n)
{
	unsigned i;

	for (i = 0; i + 1 < n; i++)
		v[i] = v[i + 1];
	v[n - 1u] = 0;
}

static void dfilt_advance(struct ccid4_rx *s, uint64_t now_ns)
{
	if (!s->dfilt_start_ns) {
		s->dfilt_start_ns = now_ns;
		return;
	}
	if (now_ns < s->dfilt_start_ns)
		s->dfilt_start_ns = now_ns;
	if (now_ns - s->dfilt_start_ns >=
	    CCID4_DFILT_BIN_NS * CCID4_DFILT_BINS) {
		dfilt_reset(s);
		s->dfilt_start_ns = now_ns;
		return;
	}
	while (now_ns - s->dfilt_start_ns >= CCID4_DFILT_BIN_NS) {
		shift_u32(s->dfilt_min, CCID4_DFILT_BINS, UINT32_MAX);
		s->dfilt_start_ns += CCID4_DFILT_BIN_NS;
	}
}

static void log_advance(struct ccid4_rx *s, uint64_t now_ns)
{
	if (!s->log_start_ns) {
		s->log_start_ns = now_ns;
		return;
	}
	if (now_ns < s->log_start_ns)
		s->log_start_ns = now_ns;
	if (now_ns - s->log_start_ns >= CCID4_LOG_BIN_NS * CCID4_LOG_BINS) {
		log_reset(s);
		s->log_start_ns = now_ns;
		return;
	}
	while (now_ns - s->log_start_ns >= CCID4_LOG_BIN_NS) {
		shift_u16(s->log_recv, CCID4_LOG_BINS);
		shift_u16(s->log_lost, CCID4_LOG_BINS);
		shift_u16(s->log_ce, CCID4_LOG_BINS);
		shift_u16(s->log_ect, CCID4_LOG_BINS);
		shift_u8(s->log_any_loss, CCID4_LOG_BINS);
		shift_u8(s->log_any_high, CCID4_LOG_BINS);
		s->log_start_ns += CCID4_LOG_BIN_NS;
	}
}

static uint32_t dfilt_min_of(const struct ccid4_rx *s)
{
	unsigned i;
	uint32_t m = UINT32_MAX;

	for (i = 0; i < CCID4_DFILT_BINS; i++)
		if (s->dfilt_min[i] < m)
			m = s->dfilt_min[i];
	return m == UINT32_MAX ? 0 : m;
}

static int32_t base_delay_of(const struct ccid4_rx *s)
{
	unsigned i;
	int32_t m;
	int any = 0;

	if (s->base_init) {
		m = s->cur_min;
		any = 1;
	} else {
		m = 0;
	}
	for (i = 0; i < s->n_hist && i < CCID4_BASE_HIST; i++) {
		if (!any || s->base_hist[i] < m)
			m = s->base_hist[i];
		any = 1;
	}
	return any ? m : 0;
}

static void ledbat_note(struct ccid4_rx *s, int32_t d_fwd, uint64_t now_ns)
{
	if (!s->base_init) {
		s->cur_min = d_fwd;
		s->minute_start_ns = now_ns;
		s->base_init = 1;
		s->n_hist = 0;
		return;
	}
	if (now_ns < s->minute_start_ns)
		s->minute_start_ns = now_ns;
	while (now_ns - s->minute_start_ns >= CCID4_MINUTE_NS) {
		if (s->n_hist < CCID4_BASE_HIST) {
			s->base_hist[s->n_hist] = s->cur_min;
			s->n_hist++;
		} else {
			unsigned i;

			for (i = 0; i + 1 < CCID4_BASE_HIST; i++)
				s->base_hist[i] = s->base_hist[i + 1];
			s->base_hist[CCID4_BASE_HIST - 1u] = s->cur_min;
		}
		s->minute_start_ns += CCID4_MINUTE_NS;
		s->cur_min = d_fwd;
	}
	if (d_fwd < s->cur_min)
		s->cur_min = d_fwd;
}

static uint32_t compute_x_curr(const struct gmtp_cc_ctx *c,
			       const struct ccid4_rx *s, uint32_t d_queue)
{
	uint32_t qth = ccid4_qth(c);
	uint32_t d_tilde, mark, loss, p_mark, p_loss;
	uint32_t arg_q16;
	int warp = 0;

	if (s->events && s->loss_int) {
		uint64_t exp = (uint64_t)CCID4_MULTILOSS * s->loss_int;

		if (s->pkts_since_loss <= exp)
			warp = 1;
	}
	if (d_queue < qth || !warp)
		d_tilde = d_queue;
	else {
		uint32_t over = d_queue - qth;

		arg_q16 = (uint32_t)gmtp_cc_muldiv64(over, GMTP_CC_Q16_05, qth);
		d_tilde = (uint32_t)gmtp_cc_mul_q16(qth,
						    gmtp_cc_exp_neg_q16(arg_q16));
	}
	p_mark = s->p_mark_ppm;
	p_loss = s->p_loss_ppm;
	if (ccid4_ecn(c) == 2)
		mark = 0;
	else if (p_mark) {
		uint64_t t = gmtp_cc_muldiv64(p_mark, p_mark, CCID4_PMRREF_PPM);

		mark = (uint32_t)gmtp_cc_muldiv64(t, CCID4_DMARK_US,
						  CCID4_PMRREF_PPM);
	} else {
		mark = 0;
	}
	if (p_loss) {
		uint64_t t = gmtp_cc_muldiv64(p_loss, p_loss, CCID4_PLRREF_PPM);

		loss = (uint32_t)gmtp_cc_muldiv64(t, CCID4_DLOSS_US,
						  CCID4_PLRREF_PPM);
	} else {
		loss = 0;
	}
	if (d_tilde > UINT32_MAX - mark)
		d_tilde = UINT32_MAX;
	else
		d_tilde += mark;
	if (d_tilde > UINT32_MAX - loss)
		return UINT32_MAX;
	return d_tilde + loss;
}

static void refresh_log_stats(struct gmtp_cc_ctx *c, struct ccid4_rx *s)
{
	unsigned i;
	uint32_t recv = 0, lost = 0, ce = 0, ect = 0;
	int any_loss = 0, any_high = 0;

	for (i = 0; i < CCID4_LOG_BINS; i++) {
		recv += s->log_recv[i];
		lost += s->log_lost[i];
		ce += s->log_ce[i];
		ect += s->log_ect[i];
		if (s->log_any_loss[i])
			any_loss = 1;
		if (s->log_any_high[i])
			any_high = 1;
	}
	s->p_loss_ppm = ppm_of(lost, recv ? recv : 1u);
	s->p_mark_ppm = ppm_of(ce, ect ? ect : (ce ? ce : 1u));
	if (!ect && !ce)
		s->p_mark_ppm = 0;
	s->rmode = (any_loss || any_high) ? 1 : 0;
	s->qdelay_raw_us = dfilt_min_of(s);
	s->x_curr = compute_x_curr(c, s, s->qdelay_raw_us);
	s->qdelay_us = s->x_curr;
}

static void ccid4_rx_init(struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	struct ccid4_rx *s = rx(c);

	if (!s)
		return;
	gmtp_hal_memset(s, 0, sizeof(*s));
	dfilt_reset(s);
	s->last_fb_ns = now_ns;
	s->rtt_us = c->start_srtt_us ? c->start_srtt_us : 0;
	s->s_true = ccid4_s_nom(c);
}

static void update_rx_rtt(struct ccid4_rx *s, uint32_t tstamp_ms, uint64_t now_ns)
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

static void note_loss_event(struct ccid4_rx *s, uint32_t lost, uint64_t now_ns)
{
	uint64_t rtt_ns;
	int new_event;

	s->lost_pkts += lost;
	s->seen_loss = 1;
	if (s->loss_int == 0)
		s->loss_int = s->pkts_since_loss ? s->pkts_since_loss : lost;
	else if (s->pkts_since_loss)
		s->loss_int = (s->loss_int + s->pkts_since_loss) / 2u;
	s->pkts_since_loss = 0;
	rtt_ns = (uint64_t)(s->rtt_us ? s->rtt_us : 1000u) * 1000ull;
	new_event = !s->last_loss_event_ns ||
		    now_ns - s->last_loss_event_ns >= rtt_ns;
	if (!new_event)
		return;
	s->new_loss = 1;
	s->last_loss_event_ns = now_ns;
	s->events++;
}

static unsigned log_idx(const struct ccid4_rx *s, uint64_t now_ns)
{
	uint64_t off;
	unsigned idx;

	if (!s->log_start_ns)
		return 0;
	off = now_ns - s->log_start_ns;
	idx = (unsigned)gmtp_cc_div64(off, CCID4_LOG_BIN_NS);
	if (idx >= CCID4_LOG_BINS)
		idx = CCID4_LOG_BINS - 1u;
	return idx;
}

static unsigned dfilt_idx(const struct ccid4_rx *s, uint64_t now_ns)
{
	uint64_t off;
	unsigned idx;

	if (!s->dfilt_start_ns)
		return 0;
	off = now_ns - s->dfilt_start_ns;
	idx = (unsigned)gmtp_cc_div64(off, CCID4_DFILT_BIN_NS);
	if (idx >= CCID4_DFILT_BINS)
		idx = CCID4_DFILT_BINS - 1u;
	return idx;
}

static void ccid4_on_data(struct gmtp_cc_ctx *c, uint32_t seq, uint32_t tstamp_ms,
			  uint32_t bytes, uint8_t ecn, uint64_t now_ns)
{
	struct ccid4_rx *s = rx(c);
	uint32_t gap, qdelay = 0;
	unsigned li, di;
	uint8_t mode = ccid4_ecn(c);
	int is_ce = 0, is_ect = 0, is_loss = 0;

	if (!s)
		return;
	s->bytes += bytes;
	s->pkts++;
	s->s_bytes += bytes;
	s->s_pkts++;
	if (s->s_pkts)
		s->s_true = (uint32_t)gmtp_cc_div64(s->s_bytes, s->s_pkts);
	s->pkts_since_loss++;
	s->last_data_ns = now_ns;
	update_rx_rtt(s, tstamp_ms, now_ns);

	if (tstamp_ms) {
		uint32_t now_ms = (uint32_t)gmtp_cc_div64(now_ns, 1000000u);
		int32_t d_fwd = (int32_t)(now_ms - tstamp_ms);
		int32_t base;

		ledbat_note(s, d_fwd, now_ns);
		base = base_delay_of(s);
		if (d_fwd > base) {
			uint64_t us = (uint64_t)(d_fwd - base) * 1000ull;

			qdelay = us > 0xFFFFFFFFull ? 0xFFFFFFFEu : (uint32_t)us;
		} else
			qdelay = 0;
		dfilt_advance(s, now_ns);
		di = dfilt_idx(s, now_ns);
		if (qdelay < s->dfilt_min[di])
			s->dfilt_min[di] = qdelay;
		if (s->last_qdelay || qdelay) {
			/* owd_trend in us/s from the last two filtered mins. */
			uint32_t filt = dfilt_min_of(s);
			int32_t diff = (int32_t)filt - (int32_t)s->last_qdelay;
			uint32_t iv = s->last_interval_us ? s->last_interval_us
							  : 1000u;

			s->owd_trend = (int32_t)gmtp_cc_smuldiv64(diff,
								  1000000u, iv);
			s->last_qdelay = filt;
		}
		s->qdelay_raw_us = dfilt_min_of(s);
	}

	if (ecn == 3)
		is_ce = 1;
	if (ecn == 1 || ecn == 2 || ecn == 3)
		is_ect = 1;
	if (is_ce)
		s->ce_pkts++;
	if (is_ect)
		s->ect_pkts++;
	/* Classic ECN: every CE is counted as loss (RFC 3168). */
	if (mode == 1 && is_ce) {
		note_loss_event(s, 1, now_ns);
		is_loss = 1;
	}

	if (!s->have_seq) {
		s->have_seq = 1;
		s->ack_seq = seq;
	} else if (seq != s->ack_seq && seq_gt(seq, s->ack_seq)) {
		if (seq == s->ack_seq + 1u) {
			s->ack_seq = seq;
			for (;;) {
				unsigned i, found = CCID4_NDUPACK;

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
		} else {
			if (s->n_ooo < CCID4_NDUPACK) {
				s->ooo[s->n_ooo] = seq;
				s->n_ooo++;
			} else if (seq_gt(seq, s->ooo[0])) {
				s->ooo[0] = seq;
			}
			if (s->n_ooo >= CCID4_NDUPACK) {
				gap = seq - (s->ack_seq + 1u);
				if (gap > 0 && gap < 1000000u) {
					note_loss_event(s, gap, now_ns);
					is_loss = 1;
				}
				s->ack_seq = seq;
				s->n_ooo = 0;
			}
		}
	}

	log_advance(s, now_ns);
	li = log_idx(s, now_ns);
	if (s->log_recv[li] < 0xFFFFu)
		s->log_recv[li]++;
	if (is_loss && s->log_lost[li] < 0xFFFFu)
		s->log_lost[li]++;
	if (is_ce && mode == 2 && s->log_ce[li] < 0xFFFFu)
		s->log_ce[li]++;
	if (is_ect && s->log_ect[li] < 0xFFFFu)
		s->log_ect[li]++;
	if (is_loss)
		s->log_any_loss[li] = 1;
	if (s->qdelay_raw_us >= CCID4_QEPS_US)
		s->log_any_high[li] = 1;
	refresh_log_stats(c, s);
}

static bool ccid4_fb_due(const struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	const struct ccid4_rx *s = ctx_rx(c);
	uint32_t iv_us, rtt;

	if (!s)
		return 0;
	if (s->new_loss)
		return 1;
	if (c->params && c->params->fb_interval_ms)
		iv_us = c->params->fb_interval_ms * 1000u;
	else {
		rtt = s->rtt_us ? s->rtt_us : 1000u;
		iv_us = rtt < CCID4_DELTA_US ? rtt : CCID4_DELTA_US;
		if (ccid4_ecn(c) == 2 && iv_us < CCID4_L4S_FLOOR_US)
			iv_us = CCID4_L4S_FLOOR_US;
	}
	return now_ns - s->last_fb_ns >= (uint64_t)iv_us * 1000ull;
}

static uint32_t rx_legacy(const struct gmtp_cc_ctx *c, const struct ccid4_rx *s)
{
	uint64_t x_eq, lim, out;
	uint32_t rtt, st;

	if (s->pkts == 0 && s->x_recv == 0 && s->last_legacy == 0 &&
	    s->last_interval_us == 0)
		return 0;
	rtt = s->rtt_us ? s->rtt_us : 1000;
	st = s->s_true ? s->s_true : ccid4_s_nom(c);
	lim = s->x_recv > (UINT64_MAX >> 1) ? UINT64_MAX : s->x_recv * 2ull;
	if (s->p_loss_ppm == 0 || !s->seen_loss)
		out = lim;
	else {
		x_eq = gmtp_ccid1_calc_x_sp(ccid4_s_nom(c), rtt, s->p_loss_ppm,
					    st, 60u);
		out = x_eq < lim ? x_eq : lim;
	}
	return sat_u32_rate(out);
}

static void ccid4_build_fb(struct gmtp_cc_ctx *c, struct gmtp_cc_fb *out,
			   uint64_t now_ns)
{
	struct ccid4_rx *s = rx(c);
	uint64_t delta_us, xr;
	uint32_t interval_us;

	if (!s || !out)
		return;
	refresh_log_stats(c, s);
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
	out->loss_event_rate_ppm = s->p_loss_ppm;
	out->recv_pkts = s->pkts;
	out->lost_pkts = s->lost_pkts;
	out->ce_pkts = s->ce_pkts;
	out->qdelay_us = s->x_curr;
	out->qdelay_raw_us = s->qdelay_raw_us;
	out->owd_trend = s->owd_trend;
	out->ccid = GMTP_CCID_LOWLAT;
	out->flags |= GMTP_CC_FB_NADA_X | GMTP_CC_FB_DELAY_VALID;
	if (s->rmode)
		out->flags |= GMTP_CC_FB_RMODE;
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
	s->ect_pkts = 0;
	s->new_loss = 0;
	s->last_fb_ns = now_ns;
}

static uint32_t ccid4_legacy_rate(const struct gmtp_cc_ctx *c)
{
	const struct ccid4_rx *s = ctx_rx(c);

	return s ? s->last_legacy : 0;
}

static void ccid4_get_metrics(const struct gmtp_cc_ctx *c,
			      struct gmtp_cc_metrics *m)
{
	if (!m)
		return;
	gmtp_hal_memset(m, 0, sizeof(*m));
	m->ccid = GMTP_CCID_LOWLAT;
	if (c->params && c->params->min_interval_us)
		m->flags |= GMTP_CC_MET_F_MIN_INTERVAL;
	if (c->role == GMTP_CC_ROLE_TX) {
		const struct ccid4_tx *s = ctx_tx(c);

		if (s) {
			m->allowed_rate = allowed_of(s);
			m->pacing_rate = s->pacing;
			m->recv_rate = s->r_recv;
			m->srtt_us = s->rtt_us;
			m->qdelay_us = s->qdelay_us;
			m->loss_ppm = s->p_ppm;
			m->ce_ppm = s->ce_ppm;
			m->n_feedback = s->n_fb;
			m->n_cong_events = s->n_cong;
			m->state = s->rmode;
			m->limiting_reporter = s->clr == 0xFF ? 0 : s->clr;
			if (s->classic)
				m->flags |= GMTP_CC_MET_F_L4S_CLASSIC;
		}
	} else {
		const struct ccid4_rx *s = ctx_rx(c);

		if (s) {
			m->allowed_rate = s->last_legacy;
			m->recv_rate = s->x_recv;
			m->srtt_us = s->rtt_us;
			m->qdelay_us = s->qdelay_raw_us;
			m->loss_ppm = s->p_loss_ppm;
			m->ce_ppm = s->p_mark_ppm;
			m->state = s->rmode;
		}
	}
}

const struct gmtp_cc_ops gmtp_ccid4_ops = {
	.version = GMTP_CC_OPS_VERSION,
	.size = (uint16_t)sizeof(struct gmtp_cc_ops),
	.ccid = GMTP_CCID_LOWLAT,
	.flags = GMTP_CC_OPS_F_MCAST_OK | GMTP_CC_OPS_F_NEEDS_OWD,
	.name = "lowlat",
	.tx_priv_size = (uint32_t)sizeof(struct ccid4_tx),
	.rep_priv_size = (uint32_t)sizeof(struct ccid4_rep),
	.rx_priv_size = (uint32_t)sizeof(struct ccid4_rx),
	.validate_params = ccid4_validate,
	.tx_init = ccid4_tx_init,
	.rep_init = ccid4_rep_init,
	.on_feedback = ccid4_on_feedback,
	.on_nofeedback = ccid4_on_nofeedback,
	.on_sent = ccid4_on_sent,
	.rep_rate = ccid4_rep_rate,
	.pacing_rate = ccid4_pacing,
	.next_timer_ns = ccid4_next_timer,
	.rx_init = ccid4_rx_init,
	.on_data = ccid4_on_data,
	.fb_due = ccid4_fb_due,
	.build_fb = ccid4_build_fb,
	.legacy_rate = ccid4_legacy_rate,
	.get_metrics = ccid4_get_metrics,
};
