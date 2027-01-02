/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * ccid1.c - CCID-1 (`tfrc-sp`): TFRC (RFC 5348) with TFRC-SP loss rules
 * and limiting-receiver aggregation (#139, docs/spec/congestion-control-ccid.md
 * Sections 5.2, 9.2 and 9.4).
 *
 * The kernel loss-history and packet-history of gmtp/common/net/gmtp/mcc/
 * are reimplemented here without allocation, sk_buff or kmem_cache, so the
 * same code runs in the portable core, libgmtp, relayd and the Linux
 * kernel adapter. CCID-0 keeps gmtp_mcc_calc_x() and its table unchanged.
 */
#include "gmtp/cc.h"

#define CCID1_NDUPACK     3u
#define CCID1_NINTERVAL   8u
#define CCID1_LIH         9u
#define CCID1_S_NOM       1460u
#define CCID1_H_V4        60u
#define CCID1_T_MBI_S     64u
#define CCID1_Q16_ONE     65536u

/* Weights 1, 1, 1, 1, 0.8, 0.6, 0.4, 0.2 in Q16 (Section 5.2.1). */
static const uint32_t ccid1_w_q16[CCID1_NINTERVAL] = {
	65536u, 65536u, 65536u, 65536u, 52429u, 39322u, 26214u, 13107u
};

/* ---- direct fixed-point f(p) (Section 5.2.2 item 1) ---- */

uint32_t gmtp_ccid1_f_q20(uint32_t p_ppm)
{
	uint64_t t1, t2, pq, g, f;

	if (p_ppm < 1)
		p_ppm = 1;
	if (p_ppm > 1000000u)
		p_ppm = 1000000u;
	t1 = gmtp_cc_isqrt64(gmtp_cc_div64((uint64_t)p_ppm << 41, 3000000));
	t2 = gmtp_cc_isqrt64(gmtp_cc_div64((uint64_t)3 * p_ppm << 40, 8000000));
	pq = gmtp_cc_div64((uint64_t)p_ppm << 20, 1000000);
	g = ((uint64_t)1 << 20) + 32ull * ((pq * pq) >> 20);
	f = t1 + ((12ull * ((t2 * pq) >> 20) * g) >> 20);
	if (f > 0xFFFFFFFFull)
		return 0xFFFFFFFFu;
	if (f == 0)
		return 1;
	return (uint32_t)f;
}

uint64_t gmtp_ccid1_calc_x(uint16_t s, uint32_t rtt_us, uint32_t p_ppm)
{
	uint32_t f;
	uint64_t den;

	if (s == 0)
		s = 1;
	if (rtt_us == 0)
		rtt_us = 1;
	f = gmtp_ccid1_f_q20(p_ppm);
	den = (uint64_t)rtt_us * (uint64_t)f;
	if (den == 0)
		return UINT64_MAX;
	return gmtp_cc_div64(((uint64_t)s * 1000000ull) << 20, den);
}

/* Header-corrected TFRC-SP rate: X_nominal * s_true / (s_true + H). */
uint64_t gmtp_ccid1_calc_x_sp(uint16_t s_nom, uint32_t rtt_us, uint32_t p_ppm,
			      uint32_t s_true, uint32_t h)
{
	uint64_t x, num, den;

	if (s_nom == 0)
		s_nom = CCID1_S_NOM;
	x = gmtp_ccid1_calc_x(s_nom, rtt_us, p_ppm);
	if (h == 0)
		return x;
	if (s_true == 0)
		s_true = s_nom;
	den = (uint64_t)s_true + (uint64_t)h;
	num = x;
	/* x * s_true / (s_true + H), 64-bit, saturating. */
	if (s_true && num > gmtp_cc_div64(UINT64_MAX, s_true))
		return gmtp_cc_div64(UINT64_MAX, den) * (uint64_t)s_true;
	return gmtp_cc_div64(num * (uint64_t)s_true, den);
}

/*
 * Invert the equation: the smallest p such that X(s, R, p) <= x (or 1 if
 * even p = 1 is already at or below x). Used for the first loss interval.
 */
uint32_t gmtp_ccid1_invert_rate(uint16_t s, uint32_t rtt_us, uint64_t x)
{
	uint32_t lo = 1, hi = 1000000u, mid, best = 1000000u;

	if (x == 0)
		return 1000000u;
	while (lo <= hi) {
		uint64_t xm;

		mid = lo + (hi - lo) / 2u;
		xm = gmtp_ccid1_calc_x(s, rtt_us, mid);
		if (xm > x) {
			lo = mid + 1u;
		} else {
			best = mid;
			if (mid == 0)
				break;
			hi = mid - 1u;
		}
	}
	return best;
}

/* ---- RX loss detection and TFRC-SP history ---- */

struct ccid1_ooo {
	uint32_t seq;
	uint32_t tstamp_ms;
	uint64_t rx_ns;
	uint8_t  used;
};

struct ccid1_li {
	uint32_t start_seq;  /* highest received seq before the loss event */
	uint32_t last_seq;   /* last seq attributed to this interval */
	uint32_t n;          /* packets in the interval (sequence span) */
	uint32_t k;          /* lost or CE-marked packets */
	uint64_t start_ns;
	uint32_t rtt_us;
	uint8_t  closed;
};

struct ccid1_rx {
	uint32_t ack_seq;
	uint8_t  have_seq;
	struct ccid1_ooo ooo[CCID1_NDUPACK];
	struct ccid1_li  li[CCID1_LIH]; /* li[0] is I_0 (current) */
	uint8_t  n_li;                  /* number of closed intervals + I_0 */
	uint32_t i_mean_q16;
	uint32_t p_ppm;
	uint32_t rtt_us;
	uint32_t last_tstamp_ms;
	uint64_t last_data_ns;
	uint64_t last_fb_ns;
	uint64_t bytes;
	uint32_t pkts;
	uint32_t lost_pkts;
	uint32_t ce_pkts;
	uint64_t x_recv;
	uint32_t last_legacy;
	uint32_t last_interval_us;
	uint8_t  seen_loss;
	uint8_t  new_loss;
	uint16_t s_true;
	uint32_t s_bytes;
	uint32_t s_pkts;
};

struct ccid1_rep {
	uint32_t p_ppm;
	uint32_t rtt_us;
	uint64_t x_recv;
	uint64_t rate;
	uint8_t  valid;
};

struct ccid1_tx {
	uint64_t x;
	uint64_t x_recv;
	uint64_t x_recv_max_dl;
	uint64_t last_fb_ns;
	uint64_t nofb_due_ns;
	uint64_t bytes_sent;
	uint32_t pkts_sent;
	uint32_t rtt_us;
	uint32_t p_ppm;
	uint32_t s_true;
	uint32_t s_bytes;
	uint32_t s_pkts;
	uint8_t  seen_loss;
	uint8_t  in_slow_start;
	uint8_t  data_limited;
	uint8_t  clr;
	uint8_t  started;
};

GMTP_HAL_STATIC_ASSERT(sizeof(struct ccid1_rx) <= GMTP_CC_RX_PRIV_MAX,
		       "ccid1_rx must fit in rx_priv");
GMTP_HAL_STATIC_ASSERT(sizeof(struct ccid1_tx) <= GMTP_CC_TX_PRIV_MAX,
		       "ccid1_tx must fit in tx_priv");
GMTP_HAL_STATIC_ASSERT(sizeof(struct ccid1_rep) <= GMTP_CC_REP_PRIV_MAX,
		       "ccid1_rep must fit in rep_priv");

static int seq_geq(uint32_t a, uint32_t b)
{
	return (int32_t)(a - b) >= 0;
}

static int seq_gt(uint32_t a, uint32_t b)
{
	return (int32_t)(a - b) > 0;
}

static uint32_t seq_delta(uint32_t a, uint32_t b)
{
	return a - b;
}

static struct ccid1_tx *tx(struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (struct ccid1_tx *)c->priv : 0;
}

static const struct ccid1_tx *ctx_tx(const struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (const struct ccid1_tx *)c->priv : 0;
}

static struct ccid1_rx *rx(struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (struct ccid1_rx *)c->priv : 0;
}

static const struct ccid1_rx *ctx_rx(const struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (const struct ccid1_rx *)c->priv : 0;
}

static struct gmtp_cc_leg_state *leg_of(struct gmtp_cc_ctx *c)
{
	if (!c)
		return 0;
	return (struct gmtp_cc_leg_state *)((char *)c -
		GMTP_HAL_OFFSETOF(struct gmtp_cc_leg_state, ctx));
}

static const struct gmtp_cc_leg_state *cleg_of(const struct gmtp_cc_ctx *c)
{
	if (!c)
		return 0;
	return (const struct gmtp_cc_leg_state *)((const char *)c -
		GMTP_HAL_OFFSETOF(struct gmtp_cc_leg_state, ctx));
}

static struct ccid1_rep *rep_priv(struct gmtp_cc_ctx *c, unsigned slot)
{
	struct gmtp_cc_leg_state *l = leg_of(c);

	if (!l || slot >= GMTP_CC_MAX_REPORTERS)
		return 0;
	return (struct ccid1_rep *)(l->rep_priv + slot * GMTP_CC_REP_PRIV_MAX);
}

static const struct ccid1_rep *crep_priv(const struct gmtp_cc_ctx *c,
					 unsigned slot)
{
	const struct gmtp_cc_leg_state *l = cleg_of(c);

	if (!l || slot >= GMTP_CC_MAX_REPORTERS)
		return 0;
	return (const struct ccid1_rep *)(l->rep_priv + slot * GMTP_CC_REP_PRIV_MAX);
}

static uint16_t ccid1_s_nom(const struct gmtp_cc_ctx *c)
{
	uint32_t s = CCID1_S_NOM;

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

static uint32_t ccid1_header_h(const struct gmtp_cc_ctx *c)
{
	if (c->params && c->params->header_h)
		return c->params->header_h;
	/* Native GMTP over IPv4 unless the caller overrides header_h. */
	return CCID1_H_V4;
}

static uint32_t ccid1_t_mbi(const struct gmtp_cc_ctx *c)
{
	if (c->params && c->params->t_mbi_s)
		return c->params->t_mbi_s;
	return CCID1_T_MBI_S;
}

static uint64_t ccid1_floor(const struct gmtp_cc_ctx *c)
{
	if (c->params && c->params->rate_min)
		return c->params->rate_min;
	if (c->media_rate)
		return gmtp_cc_div64(c->media_rate, 4);
	return 0;
}

static uint32_t ccid1_s_true(const struct gmtp_cc_ctx *c, uint32_t observed)
{
	uint16_t nom = ccid1_s_nom(c);

	return observed ? observed : nom;
}

static uint64_t ccid1_x_eq(const struct gmtp_cc_ctx *c, uint32_t p_ppm,
			   uint32_t rtt_us, uint32_t s_true)
{
	return gmtp_ccid1_calc_x_sp(ccid1_s_nom(c), rtt_us, p_ppm, s_true,
				    ccid1_header_h(c));
}

static uint64_t ccid1_x_init(const struct gmtp_cc_ctx *c, uint32_t rtt_us)
{
	uint32_t s = ccid1_s_nom(c);
	uint32_t w, two_s, four_s;

	if (c->start_rate)
		return c->start_rate;
	if (rtt_us == 0)
		rtt_us = c->start_srtt_us ? c->start_srtt_us : 100000u;
	two_s = s * 2u;
	four_s = s * 4u;
	w = two_s > 4380u ? two_s : 4380u;
	if (w > four_s)
		w = four_s;
	return gmtp_cc_div64((uint64_t)w * 1000000ull, rtt_us);
}

static uint64_t ccid1_x_mbi(const struct gmtp_cc_ctx *c, uint32_t s_true)
{
	uint32_t t = ccid1_t_mbi(c);

	if (t == 0)
		t = CCID1_T_MBI_S;
	if (s_true == 0)
		s_true = ccid1_s_nom(c);
	return gmtp_cc_div64(s_true, t);
}

static uint64_t apply_floor_minint(const struct gmtp_cc_ctx *c, uint64_t x,
				   uint32_t s_true)
{
	uint64_t fl = ccid1_floor(c);
	uint64_t mbi = ccid1_x_mbi(c, s_true);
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

static uint32_t sat_u32_rate(uint64_t x)
{
	if (x == 0)
		return 0;
	if (x >= 0xFFFFFFFFull)
		return 0xFFFFFFFEu;
	return (uint32_t)x;
}

/* ---- I_mean (RFC 5348 §5.4 + TFRC-SP I_0 and N/K rules) ---- */

/* I_0 is included only after more than two RTTs (RFC 4828 Section 3). */
static int i0_usable(const struct ccid1_li *e, uint64_t now_ns)
{
	uint64_t dur_us, two_rtt_us;

	two_rtt_us = (uint64_t)(e->rtt_us ? e->rtt_us : 1) * 2ull;
	dur_us = (now_ns > e->start_ns) ?
		 gmtp_cc_div64(now_ns - e->start_ns, 1000u) : 0;
	return dur_us > two_rtt_us;
}

static uint64_t li_len_q16(const struct ccid1_li *e)
{
	/* n is stored as the effective packet length (already N/K when short). */
	uint32_t n = e->n ? e->n : 1;

	return (uint64_t)n << 16;
}

static void ccid1_calc_i_mean(struct ccid1_rx *s, uint64_t now_ns)
{
	unsigned k, i;
	uint64_t tot0 = 0, tot1 = 0, wtot = 0, i0, ii, w;
	uint32_t use_i0 = 0;

	if (!s || s->n_li == 0) {
		if (s)
			s->i_mean_q16 = 0;
		return;
	}
	k = s->n_li;
	if (k > CCID1_NINTERVAL)
		k = CCID1_NINTERVAL;
	/* I_0 is usable only after 2 RTTs (and when it raises the mean). */
	i0 = 0;
	if (s->n_li >= 1)
		i0 = i0_usable(&s->li[0], now_ns) ? li_len_q16(&s->li[0]) : 0;
	use_i0 = (i0 != 0);
	/* k in RFC is the number of intervals used in the second average. */
	if (!use_i0 && s->n_li < 2) {
		s->i_mean_q16 = 0;
		return;
	}
	/* tot0 uses I_0..I_{k-1}; tot1 uses I_1..I_k (or I_1..I_{n-1}). */
	for (i = 0; i < k; i++) {
		w = ccid1_w_q16[i];
		if (i == 0) {
			ii = use_i0 ? i0 : 0;
			if (use_i0) {
				tot0 += ii * w;
				wtot += w;
			}
		} else {
			ii = li_len_q16(&s->li[i]);
			tot0 += ii * w;
			wtot += w;
			tot1 += ii * ccid1_w_q16[i - 1];
		}
	}
	if (s->n_li > k) {
		/* I_k available: include it only in tot1. */
		ii = li_len_q16(&s->li[k]);
		tot1 += ii * ccid1_w_q16[k - 1];
	}
	if (!use_i0) {
		/* Mean is tot1 / weights of I_1.. (same weight set shifted). */
		if (s->n_li < 2 || wtot == 0) {
			s->i_mean_q16 = 0;
			return;
		}
		s->i_mean_q16 = (uint32_t)gmtp_cc_div64(tot1, wtot);
		return;
	}
	if (wtot == 0) {
		s->i_mean_q16 = 0;
		return;
	}
	/* RFC 5348: use I_0 only when it increases the average. */
	{
		uint64_t m0 = gmtp_cc_div64(tot0, wtot);
		uint64_t m1 = (s->n_li >= 2) ? gmtp_cc_div64(tot1, wtot) : 0;

		s->i_mean_q16 = (uint32_t)(m0 > m1 ? m0 : m1);
	}
}

static void ccid1_set_p(struct ccid1_rx *s, uint64_t now_ns)
{
	if (!s->seen_loss) {
		s->i_mean_q16 = 0;
		s->p_ppm = 0;
		return;
	}
	ccid1_calc_i_mean(s, now_ns);
	if (s->i_mean_q16 == 0) {
		s->p_ppm = 1;
		return;
	}
	s->p_ppm = (uint32_t)gmtp_cc_div64(1000000ull << 16, s->i_mean_q16);
	if (s->p_ppm < 1)
		s->p_ppm = 1;
	if (s->p_ppm > 1000000u)
		s->p_ppm = 1000000u;
}

static uint32_t interval_n(const struct ccid1_li *e)
{
	uint32_t n = seq_delta(e->last_seq, e->start_seq);

	if (n == 0)
		n = 1;
	return n;
}

static void freeze_len(struct ccid1_li *e, uint64_t end_ns)
{
	uint32_t n = interval_n(e);
	uint64_t dur_us, two;

	dur_us = (end_ns > e->start_ns) ?
		 gmtp_cc_div64(end_ns - e->start_ns, 1000u) : 0;
	two = (uint64_t)(e->rtt_us ? e->rtt_us : 1) * 2ull;
	if (e->k && dur_us <= two)
		n = (uint32_t)gmtp_cc_div64((uint64_t)n, e->k);
	e->n = n ? n : 1;
	e->closed = 1;
}

static void shift_history(struct ccid1_rx *s)
{
	unsigned i;
	unsigned last = (s->n_li >= CCID1_LIH) ? (CCID1_LIH - 1u) : s->n_li;

	for (i = last; i > 0; i--)
		s->li[i] = s->li[i - 1];
	if (s->n_li < CCID1_LIH)
		s->n_li++;
}

static void start_i0(struct ccid1_rx *s, uint32_t start_seq, uint64_t now_ns)
{
	gmtp_hal_memset(&s->li[0], 0, sizeof(s->li[0]));
	s->li[0].start_seq = start_seq;
	s->li[0].last_seq = start_seq;
	s->li[0].n = 1;
	s->li[0].k = 0;
	s->li[0].start_ns = now_ns;
	s->li[0].rtt_us = s->rtt_us ? s->rtt_us : 1000;
	s->li[0].closed = 0;
	if (s->n_li == 0)
		s->n_li = 1;
}

static void declare_loss(struct ccid1_rx *s, uint32_t lost_seq, uint64_t now_ns,
			 const struct gmtp_cc_ctx *c)
{
	uint32_t rtt = s->rtt_us ? s->rtt_us : 1000;
	uint64_t one_rtt_ns = (uint64_t)rtt * 1000ull;

	s->lost_pkts++;
	if (s->n_li > 0 && !s->li[0].closed && s->seen_loss) {
		if (now_ns - s->li[0].start_ns <= one_rtt_ns) {
			s->li[0].k++;
			if (seq_gt(lost_seq, s->li[0].last_seq))
				s->li[0].last_seq = lost_seq;
			return;
		}
		/* Close I_0 and start a new event. */
		if (seq_gt(lost_seq, s->li[0].last_seq))
			s->li[0].last_seq = lost_seq;
		freeze_len(&s->li[0], now_ns);
		shift_history(s);
		start_i0(s, lost_seq, now_ns);
		s->li[0].k = 1;
		s->new_loss = 1;
		return;
	}
	/* First loss event: invent I_1 from X_recv, then open I_0. */
	s->seen_loss = 1;
	s->new_loss = 1;
	if (s->n_li > 0 && !s->li[0].closed) {
		uint32_t p, first;
		uint16_t sn = c ? ccid1_s_nom(c) : (uint16_t)CCID1_S_NOM;

		freeze_len(&s->li[0], now_ns);
		p = gmtp_ccid1_invert_rate(sn, rtt, s->x_recv ? s->x_recv : 1);
		first = (uint32_t)gmtp_cc_div64(1000000ull, p ? p : 1);
		if (first == 0)
			first = 1;
		s->li[0].n = first;
		s->li[0].k = 0;
		s->li[0].closed = 1;
		shift_history(s);
	}
	start_i0(s, lost_seq ? (lost_seq - 1u) : 0, now_ns);
	s->li[0].k = 1;
	s->li[0].last_seq = lost_seq;
}

static void ooo_insert(struct ccid1_rx *s, uint32_t seq, uint32_t tstamp_ms,
		       uint64_t now_ns)
{
	unsigned i, j;

	for (i = 0; i < CCID1_NDUPACK; i++) {
		if (s->ooo[i].used && s->ooo[i].seq == seq)
			return;
	}
	for (i = 0; i < CCID1_NDUPACK; i++) {
		if (!s->ooo[i].used)
			break;
		if (seq_gt(s->ooo[i].seq, seq))
			break;
	}
	if (i == CCID1_NDUPACK)
		return;
	for (j = CCID1_NDUPACK - 1; j > i; j--)
		s->ooo[j] = s->ooo[j - 1];
	s->ooo[i].seq = seq;
	s->ooo[i].tstamp_ms = tstamp_ms;
	s->ooo[i].rx_ns = now_ns;
	s->ooo[i].used = 1;
}

static void ooo_drop_upto(struct ccid1_rx *s, uint32_t ack)
{
	unsigned i, o = 0;

	for (i = 0; i < CCID1_NDUPACK; i++) {
		if (!s->ooo[i].used)
			continue;
		if (seq_geq(ack, s->ooo[i].seq))
			continue;
		if (o != i)
			s->ooo[o] = s->ooo[i];
		o++;
	}
	for (i = o; i < CCID1_NDUPACK; i++)
		s->ooo[i].used = 0;
}

static unsigned ooo_count(const struct ccid1_rx *s)
{
	unsigned i, n = 0;

	for (i = 0; i < CCID1_NDUPACK; i++)
		if (s->ooo[i].used)
			n++;
	return n;
}

static void drain_ooo(struct ccid1_rx *s)
{
	unsigned i;

	for (;;) {
		int found = 0;

		for (i = 0; i < CCID1_NDUPACK; i++) {
			if (s->ooo[i].used && s->ooo[i].seq == s->ack_seq + 1u) {
				s->ack_seq = s->ooo[i].seq;
				s->ooo[i].used = 0;
				found = 1;
				break;
			}
		}
		if (!found)
			break;
	}
	ooo_drop_upto(s, s->ack_seq);
}

static void maybe_declare_losses(struct ccid1_rx *s, uint64_t now_ns,
				 const struct gmtp_cc_ctx *c)
{
	/* A missing packet p (= ack+1) is lost once 3 higher seqs arrived. */
	while (ooo_count(s) >= CCID1_NDUPACK) {
		uint32_t lost = s->ack_seq + 1u;

		declare_loss(s, lost, now_ns, c);
		s->ack_seq = lost;
		drain_ooo(s);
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

/* ---- ops ---- */

static int ccid1_validate(const struct gmtp_cc_params *p,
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
	if (p->header_h > 65535u)
		return GMTP_EINVAL;
	if (p->t_mbi_s > 3600u)
		return GMTP_EINVAL;
	if (p->rate_min == 0 && media_rate == 0)
		return GMTP_EINVAL;
	return GMTP_OK;
}

static void arm_nofb(struct gmtp_cc_ctx *c, struct ccid1_tx *s, uint64_t now_ns)
{
	uint32_t rtt = s->rtt_us ? s->rtt_us : (c->start_srtt_us ? c->start_srtt_us
								  : 100000u);
	uint32_t st = s->s_true ? s->s_true : ccid1_s_nom(c);
	uint64_t a, b, x = s->x ? s->x : 1;

	a = (uint64_t)rtt * 4ull;
	b = gmtp_cc_div64(2ull * (uint64_t)st * 1000000ull, x);
	s->nofb_due_ns = now_ns + (a > b ? a : b) * 1000ull;
}

static void ccid1_tx_init(struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	struct ccid1_tx *s = tx(c);
	uint32_t rtt;

	if (!s)
		return;
	gmtp_hal_memset(s, 0, sizeof(*s));
	rtt = c->start_srtt_us ? c->start_srtt_us : 100000u;
	s->rtt_us = rtt;
	s->x = ccid1_x_init(c, rtt);
	s->x = apply_floor_minint(c, s->x, ccid1_s_nom(c));
	s->in_slow_start = 1;
	s->started = 1;
	s->last_fb_ns = now_ns;
	s->clr = 0xFF;
	arm_nofb(c, s, now_ns);
}

static void ccid1_rep_init(struct gmtp_cc_ctx *c, unsigned slot, uint64_t now_ns)
{
	struct ccid1_rep *r = rep_priv(c, slot);

	(void)now_ns;
	if (r)
		gmtp_hal_memset(r, 0, sizeof(*r));
}

static uint64_t recv_limit_of(const struct ccid1_tx *s, uint64_t x_recv)
{
	uint64_t lim;

	if (x_recv > (UINT64_MAX >> 1))
		lim = UINT64_MAX;
	else
		lim = x_recv * 2ull;
	if (s->data_limited && s->x_recv_max_dl > lim)
		lim = s->x_recv_max_dl;
	return lim;
}

static uint64_t rate_from_sample(const struct gmtp_cc_ctx *c, uint32_t p_ppm,
				 uint32_t rtt_us, uint64_t x_recv,
				 uint32_t s_true, int seen_loss,
				 struct ccid1_tx *st)
{
	uint64_t x, lim;

	if (rtt_us == 0)
		rtt_us = 1000;
	s_true = ccid1_s_true(c, s_true);
	if (!seen_loss || p_ppm == 0) {
		/* Slow start doubles each feedback up to 2*X_recv. */
		if (x_recv) {
			x = x_recv > (UINT64_MAX >> 1) ? UINT64_MAX : x_recv * 2ull;
			if (st && st->x) {
				uint64_t doubled = st->x > (UINT64_MAX >> 1) ?
						   UINT64_MAX : st->x * 2ull;
				if (x > doubled)
					x = doubled;
			}
		} else {
			x = st && st->x ? st->x : ccid1_x_init(c, rtt_us);
		}
	} else {
		x = ccid1_x_eq(c, p_ppm, rtt_us, s_true);
		lim = recv_limit_of(st, x_recv);
		if (x > lim)
			x = lim;
	}
	return apply_floor_minint(c, x, s_true);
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

static void ccid1_recompute_mcast(struct gmtp_cc_ctx *c, struct ccid1_tx *s,
				  uint64_t now_ns)
{
	unsigned i;
	int any = 0;
	uint64_t best = UINT64_MAX;
	uint8_t clr = 0xFF;

	for (i = 0; i < GMTP_CC_MAX_REPORTERS; i++) {
		const struct ccid1_rep *r = crep_priv(c, i);

		if (!r || !r->valid || !slot_usable(c, i, now_ns))
			continue;
		if (r->rate < best) {
			best = r->rate;
			clr = (uint8_t)i;
		}
		any = 1;
	}
	if (any) {
		s->x = apply_floor_minint(c, best, s->s_true ? s->s_true
							     : ccid1_s_nom(c));
		s->clr = clr;
	}
}

static uint32_t sample_rtt(const struct gmtp_cc_fb *fb)
{
	uint32_t r = fb->rtt_us;

	if ((fb->flags & GMTP_CC_FB_ELAPSED_VALID) && r > fb->elapsed_us)
		r -= fb->elapsed_us;
	return r;
}

static void ccid1_on_feedback(struct gmtp_cc_ctx *c, const struct gmtp_cc_fb *fb,
			      uint64_t now_ns)
{
	struct ccid1_tx *s = tx(c);
	uint32_t rtt, p;
	uint64_t x_recv;
	uint32_t s_true;

	if (!s || !fb)
		return;
	if (fb->flags & GMTP_CC_FB_LEGACY)
		return; /* framework applies the legacy cap (Section 9.3) */
	rtt = sample_rtt(fb);
	if (rtt)
		s->rtt_us = s->rtt_us ? rtt_ewma900(s->rtt_us, rtt) : rtt;
	x_recv = fb->recv_rate;
	s->x_recv = x_recv;
	if (s->data_limited) {
		if (x_recv > s->x_recv_max_dl)
			s->x_recv_max_dl = x_recv;
	} else {
		s->x_recv_max_dl = 0;
	}
	p = fb->loss_event_rate_ppm;
	if (p)
		s->seen_loss = 1;
	s->p_ppm = p;
	s_true = s->s_true ? s->s_true : ccid1_s_nom(c);
	if (c->leg == GMTP_CC_LEG_MCAST) {
		struct ccid1_rep *r = 0;

		if (fb->reporter < GMTP_CC_MAX_REPORTERS)
			r = rep_priv(c, fb->reporter);
		if (r) {
			r->p_ppm = p;
			r->rtt_us = s->rtt_us;
			r->x_recv = x_recv;
			r->rate = rate_from_sample(c, p, s->rtt_us, x_recv,
						   s_true, s->seen_loss || p, s);
			r->valid = 1;
		}
		ccid1_recompute_mcast(c, s, now_ns);
	} else {
		s->x = rate_from_sample(c, p, s->rtt_us, x_recv, s_true,
					s->seen_loss || p, s);
		if (p)
			s->in_slow_start = 0;
	}
	s->last_fb_ns = now_ns;
	s->data_limited = 0;
	arm_nofb(c, s, now_ns);
}

static void ccid1_on_nofeedback(struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	struct ccid1_tx *s = tx(c);
	uint64_t half, mbi;

	if (!s || !s->started)
		return;
	if (now_ns < s->nofb_due_ns)
		return;
	half = s->x >> 1;
	mbi = ccid1_x_mbi(c, s->s_true ? s->s_true : ccid1_s_nom(c));
	if (half < mbi)
		half = mbi;
	s->x = apply_floor_minint(c, half,
				  s->s_true ? s->s_true : ccid1_s_nom(c));
	arm_nofb(c, s, now_ns);
}

static void ccid1_on_sent(struct gmtp_cc_ctx *c, uint32_t bytes, bool app_limited,
			  uint64_t now_ns)
{
	struct ccid1_tx *s = tx(c);

	(void)now_ns;
	if (!s)
		return;
	s->bytes_sent += bytes;
	s->pkts_sent++;
	s->s_bytes += bytes;
	s->s_pkts++;
	if (s->s_pkts)
		s->s_true = (uint32_t)gmtp_cc_div64(s->s_bytes, s->s_pkts);
	if (app_limited)
		s->data_limited = 1;
}

static uint64_t ccid1_rep_rate(const struct gmtp_cc_ctx *c)
{
	const struct ccid1_tx *s = ctx_tx(c);

	return s ? s->x : 0;
}

static uint64_t ccid1_pacing(const struct gmtp_cc_ctx *c)
{
	return ccid1_rep_rate(c);
}

static uint64_t ccid1_next_timer(const struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	const struct ccid1_tx *s = ctx_tx(c);

	if (!s)
		return now_ns + 1000000000ull;
	return s->nofb_due_ns > now_ns ? s->nofb_due_ns : now_ns;
}

static void ccid1_rx_init(struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	struct ccid1_rx *s = rx(c);

	if (!s)
		return;
	gmtp_hal_memset(s, 0, sizeof(*s));
	s->last_fb_ns = now_ns;
	s->rtt_us = c->start_srtt_us ? c->start_srtt_us : 0;
	s->s_true = ccid1_s_nom(c);
}

static void update_rx_rtt(struct ccid1_rx *s, uint32_t tstamp_ms, uint64_t now_ns)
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

static void ccid1_on_data(struct gmtp_cc_ctx *c, uint32_t seq, uint32_t tstamp_ms,
			  uint32_t bytes, uint8_t ecn, uint64_t now_ns)
{
	struct ccid1_rx *s = rx(c);

	if (!s)
		return;
	s->bytes += bytes;
	s->pkts++;
	s->s_bytes += bytes;
	s->s_pkts++;
	if (s->s_pkts)
		s->s_true = (uint16_t)gmtp_cc_div64(s->s_bytes, s->s_pkts);
	s->last_data_ns = now_ns;
	update_rx_rtt(s, tstamp_ms, now_ns);
	if (ecn == 3)
		s->ce_pkts++;
	if (!s->have_seq) {
		s->have_seq = 1;
		s->ack_seq = seq;
		start_i0(s, seq, now_ns);
		return;
	}
	if (seq == s->ack_seq)
		return; /* duplicate */
	if (seq_gt(s->ack_seq, seq))
		return; /* old packet */
	if (seq == s->ack_seq + 1u) {
		s->ack_seq = seq;
		drain_ooo(s);
		if (s->n_li > 0 && !s->li[0].closed &&
		    seq_gt(seq, s->li[0].last_seq))
			s->li[0].last_seq = seq;
	} else {
		ooo_insert(s, seq, tstamp_ms, now_ns);
		if (s->n_li > 0 && !s->li[0].closed &&
		    seq_gt(seq, s->li[0].last_seq))
			s->li[0].last_seq = seq;
		maybe_declare_losses(s, now_ns, c);
	}
	if (s->n_li > 0 && !s->li[0].closed)
		s->li[0].n = interval_n(&s->li[0]);
	ccid1_set_p(s, now_ns);
	(void)ecn;
}

static bool ccid1_fb_due(const struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	const struct ccid1_rx *s = ctx_rx(c);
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

static uint32_t rx_legacy(const struct gmtp_cc_ctx *c, const struct ccid1_rx *s)
{
	uint64_t x_eq, lim, out;
	uint32_t rtt, st;

	if (s->pkts == 0 && s->x_recv == 0 && s->last_legacy == 0 &&
	    s->last_interval_us == 0)
		return 0;
	rtt = s->rtt_us ? s->rtt_us : 1000;
	st = s->s_true ? s->s_true : ccid1_s_nom(c);
	lim = s->x_recv > (UINT64_MAX >> 1) ? UINT64_MAX : s->x_recv * 2ull;
	if (s->p_ppm == 0 || !s->seen_loss)
		out = lim;
	else {
		x_eq = ccid1_x_eq(c, s->p_ppm, rtt, st);
		out = x_eq < lim ? x_eq : lim;
	}
	return sat_u32_rate(out);
}

static void ccid1_build_fb(struct gmtp_cc_ctx *c, struct gmtp_cc_fb *out,
			   uint64_t now_ns)
{
	struct ccid1_rx *s = rx(c);
	uint64_t delta_us, xr;
	uint32_t interval_us;

	if (!s || !out)
		return;
	gmtp_hal_memset(out, 0, sizeof(*out));
	delta_us = (now_ns > s->last_fb_ns) ?
		   gmtp_cc_div64(now_ns - s->last_fb_ns, 1000u) : 0;
	interval_us = delta_us > 0xFFFFFFFFull ? 0xFFFFFFFEu : (uint32_t)delta_us;
	if (interval_us == 0)
		interval_us = 1;
	xr = gmtp_cc_muldiv64(s->bytes, 1000000u, interval_us);
	s->x_recv = xr;
	s->last_interval_us = interval_us;
	ccid1_set_p(s, now_ns);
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
	out->ccid = GMTP_CCID_TFRC_SP;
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

static uint32_t ccid1_legacy_rate(const struct gmtp_cc_ctx *c)
{
	const struct ccid1_rx *s = ctx_rx(c);

	return s ? s->last_legacy : 0;
}

static void ccid1_get_metrics(const struct gmtp_cc_ctx *c,
			      struct gmtp_cc_metrics *m)
{
	if (!m)
		return;
	gmtp_hal_memset(m, 0, sizeof(*m));
	m->ccid = GMTP_CCID_TFRC_SP;
	if (c->params && c->params->min_interval_us)
		m->flags |= GMTP_CC_MET_F_MIN_INTERVAL;
	if (c->role == GMTP_CC_ROLE_TX) {
		const struct ccid1_tx *s = ctx_tx(c);

		if (s) {
			m->allowed_rate = s->x;
			m->pacing_rate = s->x;
			m->recv_rate = s->x_recv;
			m->srtt_us = s->rtt_us;
			m->loss_ppm = s->p_ppm;
			m->state = s->in_slow_start ? 1 : (s->seen_loss ? 2 : 0);
			m->limiting_reporter = s->clr == 0xFF ? 0 : s->clr;
		}
	} else {
		const struct ccid1_rx *s = ctx_rx(c);

		if (s) {
			m->allowed_rate = s->last_legacy;
			m->recv_rate = s->x_recv;
			m->srtt_us = s->rtt_us;
			m->loss_ppm = s->p_ppm;
			m->state = s->seen_loss ? 2 : 1;
		}
	}
}

const struct gmtp_cc_ops gmtp_ccid1_ops = {
	.version = GMTP_CC_OPS_VERSION,
	.size = (uint16_t)sizeof(struct gmtp_cc_ops),
	.ccid = GMTP_CCID_TFRC_SP,
	.flags = GMTP_CC_OPS_F_MCAST_OK,
	.name = "tfrc-sp",
	.tx_priv_size = (uint32_t)sizeof(struct ccid1_tx),
	.rep_priv_size = (uint32_t)sizeof(struct ccid1_rep),
	.rx_priv_size = (uint32_t)sizeof(struct ccid1_rx),
	.validate_params = ccid1_validate,
	.tx_init = ccid1_tx_init,
	.rep_init = ccid1_rep_init,
	.on_feedback = ccid1_on_feedback,
	.on_nofeedback = ccid1_on_nofeedback,
	.on_sent = ccid1_on_sent,
	.rep_rate = ccid1_rep_rate,
	.pacing_rate = ccid1_pacing,
	.next_timer_ns = ccid1_next_timer,
	.rx_init = ccid1_rx_init,
	.on_data = ccid1_on_data,
	.fb_due = ccid1_fb_due,
	.build_fb = ccid1_build_fb,
	.legacy_rate = ccid1_legacy_rate,
	.get_metrics = ccid1_get_metrics
};
