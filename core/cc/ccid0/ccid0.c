/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * ccid0.c - CCID-0 (`legacy`) adapter around core/cc/mcc and core/cc/ucc
 * (docs/spec/congestion-control-ccid.md Section 5.1 and Section 2).
 *
 * The default path is bit-for-bit the behaviour of Section 2: it does not
 * call gmtp_ucc_update() or gmtp_mcc_on_no_loss(). ucc_mode = 1 enables
 * the documented RCP update as a local choice.
 */
#include "gmtp/cc.h"

struct ccid0_tx {
	struct gmtp_ucc ucc;
	uint32_t sum;
	uint32_t nfeedbacks;
	uint32_t required_tx;
	uint32_t clients_rtt_us;
	uint32_t server_rtt_us;
	uint64_t last_timer_ns;
	uint8_t  started;
};

struct ccid0_rx {
	struct gmtp_mcc mcc;
	uint32_t rx_avg_rtt_us;
	uint32_t bytes;
	uint32_t pkts;
	uint64_t last_fb_ns;
	uint32_t last_rate;
	uint8_t  seen_loss;
};

static int ccid0_validate(const struct gmtp_cc_params *p,
			  uint64_t media_rate, uint64_t max_tx_rate)
{
	(void)media_rate;
	(void)max_tx_rate;
	if (!p)
		return GMTP_OK;
	if (p->ucc_mode > 1)
		return GMTP_EINVAL;
	if (p->ecn > 2)
		return GMTP_EINVAL;
	if ((p->mask & ~GMTP_CC_P_ALL) != 0)
		return GMTP_EINVAL;
	if ((p->flags & ~(GMTP_CC_F_FAST_CONV | GMTP_CC_F_HYSTART |
			  GMTP_CC_PREF_STRICT)) != 0)
		return GMTP_EINVAL;
	return GMTP_OK;
}

static struct ccid0_tx *tx(struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (struct ccid0_tx *)c->priv : 0;
}

static const struct ccid0_tx *ctx_tx(const struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (const struct ccid0_tx *)c->priv : 0;
}

static struct ccid0_rx *rx(struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (struct ccid0_rx *)c->priv : 0;
}

static const struct ccid0_rx *ctx_rx(const struct gmtp_cc_ctx *c)
{
	return c && c->priv ? (const struct ccid0_rx *)c->priv : 0;
}

/* rtt_ewma(avg, new, 900) = avg ? (900*avg + 100*new)/1000 : new, in us. */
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

static uint32_t div_round_closest_u32(uint32_t x, uint32_t d)
{
	if (d == 0)
		return 0;
	/* unsigned DIV_ROUND_CLOSEST: (x + d/2) / d, 32-bit / only. */
	return (x + d / 2u) / d;
}

static void ccid0_tx_init(struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	struct ccid0_tx *s = tx(c);

	if (!s)
		return;
	gmtp_hal_memset(s, 0, sizeof(*s));
	s->last_timer_ns = now_ns;
	s->server_rtt_us = 1000; /* 1 ms until a sample arrives */
	if (c->start_srtt_us)
		s->server_rtt_us = c->start_srtt_us;
	if (c->start_rate)
		s->required_tx = (c->start_rate > 0xFFFFFFFFull) ?
				  0xFFFFFFFEu : (uint32_t)c->start_rate;
	else if (c->media_rate)
		s->required_tx = (c->media_rate > 0xFFFFFFFFull) ?
				  0xFFFFFFFEu : (uint32_t)c->media_rate;
	s->started = 1;
}

static void ccid0_on_feedback(struct gmtp_cc_ctx *c, const struct gmtp_cc_fb *fb,
			      uint64_t now_ns)
{
	struct ccid0_tx *s = tx(c);
	uint32_t sample;

	(void)now_ns;
	if (!s || !fb)
		return;
	if (c->leg == GMTP_CC_LEG_MCAST) {
		if (fb->legacy_rate > 0) {
			s->nfeedbacks++;
			s->sum += fb->legacy_rate; /* 32-bit wrap is required */
		}
		if (fb->rtt_us)
			s->clients_rtt_us = rtt_ewma900(s->clients_rtt_us,
							fb->rtt_us);
		return;
	}
	/* Unicast / server path (Section 2.3): new_tx = transm_r, floor
	 * media_rate/4, cap max_tx_rate. Static UCC (default) keeps this. */
	sample = fb->legacy_rate;
	if (c->params && c->params->ucc_mode == 1) {
		struct gmtp_ucc_input in;
		int32_t r;

		gmtp_hal_memset(&in, 0, sizeof(in));
		in.r_prev = (int32_t)(s->required_tx ? s->required_tx : 1000);
		in.capacity = (int32_t)(c->max_tx_rate ? c->max_tx_rate :
					125000000);
		in.rcv_bytes = (int32_t)(fb->recv_rate > 0x7FFFFFFFull ?
					 0x7FFFFFFF : fb->recv_rate);
		in.elapsed_ms = fb->interval_us ? (int32_t)(fb->interval_us / 1000u)
						: 1;
		in.worst_rtt = fb->rtt_us ? (int32_t)(fb->rtt_us / 1000u) : 0;
		r = gmtp_ucc_update(&s->ucc, &in);
		if (r > 0)
			sample = (uint32_t)r;
	}
	if (sample == 0xFFFFFFFFu)
		sample = 0xFFFFFFFEu;
	if (c->media_rate) {
		uint64_t fl = gmtp_cc_div64(c->media_rate, 4);
		if (sample < fl && fl <= 0xFFFFFFFFull)
			sample = (uint32_t)fl;
	}
	if (c->max_tx_rate && sample > c->max_tx_rate &&
	    c->max_tx_rate <= 0xFFFFFFFFull)
		sample = (uint32_t)c->max_tx_rate;
	s->required_tx = sample;
	if (fb->rtt_us)
		s->server_rtt_us = rtt_ewma900(s->server_rtt_us, fb->rtt_us);
}

static void ccid0_on_nofeedback(struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	struct ccid0_tx *s = tx(c);
	uint32_t new_tx, floor;

	if (!s)
		return;
	s->last_timer_ns = now_ns;
	if (c->leg != GMTP_CC_LEG_MCAST)
		return;
	new_tx = s->required_tx;
	if (s->nfeedbacks > 0)
		new_tx = div_round_closest_u32(s->sum, s->nfeedbacks);
	else
		new_tx = s->required_tx / 2u;
	floor = div_round_closest_u32((uint32_t)(c->media_rate > 0xFFFFFFFFull ?
						 0xFFFFFFFEu :
						 (uint32_t)c->media_rate), 8u);
	if (c->media_rate && new_tx < floor)
		new_tx = floor;
	s->required_tx = new_tx;
	s->sum = 0;
	s->nfeedbacks = 0;
}

static uint64_t ccid0_rep_rate(const struct gmtp_cc_ctx *c)
{
	const struct ccid0_tx *s = ctx_tx(c);

	return s ? (uint64_t)s->required_tx : 0;
}

static uint64_t ccid0_pacing(const struct gmtp_cc_ctx *c)
{
	return ccid0_rep_rate(c);
}

static uint64_t ccid0_next_timer(const struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	const struct ccid0_tx *s = ctx_tx(c);
	uint32_t rtt_us, interval_us;
	uint64_t due;

	if (!s)
		return now_ns + 1000000000ull;
	rtt_us = s->server_rtt_us + s->clients_rtt_us;
	if (rtt_us == 0)
		rtt_us = 1000;
	/* 4 * (server_rtt + clients_rtt) milliseconds, as in Section 2.2. */
	interval_us = rtt_us * 4u;
	due = s->last_timer_ns + (uint64_t)interval_us * 1000ull;
	return due > now_ns ? due : now_ns;
}

static void ccid0_rx_init(struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	struct ccid0_rx *s = rx(c);
	uint16_t mss;

	if (!s)
		return;
	gmtp_hal_memset(s, 0, sizeof(*s));
	mss = c->mss ? c->mss : 1200;
	gmtp_mcc_init(&s->mcc, mss, c->start_srtt_us ? c->start_srtt_us : 1000);
	s->last_fb_ns = now_ns;
	s->last_rate = 0xFFFFFFFFu;
}

static void ccid0_on_data(struct gmtp_cc_ctx *c, uint32_t seq, uint32_t tstamp_ms,
			  uint32_t bytes, uint8_t ecn, uint64_t now_ns)
{
	struct ccid0_rx *s = rx(c);

	(void)seq;
	(void)tstamp_ms;
	(void)ecn;
	(void)now_ns;
	if (!s)
		return;
	s->bytes += bytes;
	s->pkts++;
}

static bool ccid0_fb_due(const struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	const struct ccid0_rx *s = ctx_rx(c);
	uint32_t rtt_us;

	if (!s)
		return 0;
	rtt_us = s->rx_avg_rtt_us ? s->rx_avg_rtt_us : 1000;
	return now_ns - s->last_fb_ns >= (uint64_t)rtt_us * 1000ull;
}

static void ccid0_build_fb(struct gmtp_cc_ctx *c, struct gmtp_cc_fb *out,
			   uint64_t now_ns)
{
	struct ccid0_rx *s = rx(c);
	uint32_t interval_us, p, rate;
	uint64_t delta_us;

	if (!s || !out)
		return;
	gmtp_hal_memset(out, 0, sizeof(*out));
	delta_us = (now_ns > s->last_fb_ns) ?
		   gmtp_cc_div64(now_ns - s->last_fb_ns, 1000u) : 0;
	interval_us = delta_us > 0xFFFFFFFFull ? 0xFFFFFFFEu : (uint32_t)delta_us;
	if (interval_us == 0)
		interval_us = 1;
	out->interval_us = interval_us;
	out->recv_rate = gmtp_cc_muldiv64(s->bytes, 1000000u, interval_us);
	out->recv_pkts = s->pkts;
	out->rtt_us = s->rx_avg_rtt_us;
	out->ccid = GMTP_CCID_LEGACY;
	p = s->mcc.p_ppm;
	if (p > 0) {
		rate = gmtp_mcc_calc_x(s->mcc.mss,
				       s->rx_avg_rtt_us ? s->rx_avg_rtt_us
							: s->mcc.rtt_us,
				       p);
		s->last_rate = rate;
		out->legacy_rate = rate;
		out->loss_event_rate_ppm = p;
	} else {
		s->last_rate = 0xFFFFFFFFu;
		out->legacy_rate = 0xFFFFFFFFu;
	}
	out->flags = GMTP_CC_FB_LEGACY;
	s->bytes = 0;
	s->pkts = 0;
	s->last_fb_ns = now_ns;
}

static uint32_t ccid0_legacy_rate(const struct gmtp_cc_ctx *c)
{
	const struct ccid0_rx *s = ctx_rx(c);

	return s ? s->last_rate : 0xFFFFFFFFu;
}

static void ccid0_get_metrics(const struct gmtp_cc_ctx *c,
			      struct gmtp_cc_metrics *m)
{
	if (!m)
		return;
	gmtp_hal_memset(m, 0, sizeof(*m));
	m->ccid = GMTP_CCID_LEGACY;
	if (c->role == GMTP_CC_ROLE_TX) {
		const struct ccid0_tx *s = ctx_tx(c);

		if (s) {
			m->allowed_rate = s->required_tx;
			m->pacing_rate = s->required_tx;
			m->srtt_us = s->server_rtt_us;
		}
	} else {
		const struct ccid0_rx *s = ctx_rx(c);

		if (s) {
			m->allowed_rate = s->last_rate;
			m->srtt_us = s->rx_avg_rtt_us;
			m->loss_ppm = s->mcc.p_ppm;
		}
	}
}

/* Optional: allow tests to feed an RTT / loss sample into the RX half. */
void gmtp_ccid0_rx_sample(struct gmtp_cc_ctx *c, uint32_t rtt_us, uint32_t p_ppm)
{
	struct ccid0_rx *s = rx(c);

	if (!s)
		return;
	if (rtt_us)
		s->rx_avg_rtt_us = rtt_ewma900(s->rx_avg_rtt_us, rtt_us);
	if (p_ppm) {
		s->seen_loss = 1;
		gmtp_mcc_update(&s->mcc, s->rx_avg_rtt_us, p_ppm);
	}
}

const struct gmtp_cc_ops gmtp_ccid0_ops = {
	.version = GMTP_CC_OPS_VERSION,
	.size = (uint16_t)sizeof(struct gmtp_cc_ops),
	.ccid = GMTP_CCID_LEGACY,
	.flags = GMTP_CC_OPS_F_MCAST_OK,
	.name = "legacy",
	.tx_priv_size = (uint32_t)sizeof(struct ccid0_tx),
	.rep_priv_size = 0,
	.rx_priv_size = (uint32_t)sizeof(struct ccid0_rx),
	.validate_params = ccid0_validate,
	.tx_init = ccid0_tx_init,
	.rep_init = 0,
	.on_feedback = ccid0_on_feedback,
	.on_nofeedback = ccid0_on_nofeedback,
	.on_sent = 0,
	.rep_rate = ccid0_rep_rate,
	.pacing_rate = ccid0_pacing,
	.next_timer_ns = ccid0_next_timer,
	.rx_init = ccid0_rx_init,
	.on_data = ccid0_on_data,
	.fb_due = ccid0_fb_due,
	.build_fb = ccid0_build_fb,
	.legacy_rate = ccid0_legacy_rate,
	.get_metrics = ccid0_get_metrics
};
