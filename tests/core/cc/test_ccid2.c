/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Unit tests for CCID-2 cubic (#140 / Sections 5.3, 9.2, 9.4, 11.1
 * items 1 and 10, 11.2).
 */
#include "gmtp_test.h"
#include "gmtp_hal_mock.h"
#include "gmtp/core.h"
#include "gmtp/cc.h"
#include "gmtp/addr.h"

#include <math.h>
#include <string.h>

#define C_REF       0.4
#define BETA_REF    0.7
#define ALPHA_REF   (3.0 * (1.0 - BETA_REF) / (1.0 + BETA_REF))
#define Q10         1024.0

static int rel_ok(double got, double ref, double bound)
{
	double err, lim;

	if (ref < 0)
		ref = 0;
	err = fabs(got - ref);
	lim = fabs(ref) * bound;
	if (lim < 1.0)
		lim = 1.0;
	return err <= lim;
}

static void init_tx(struct gmtp_cc_leg_state *l, struct gmtp_core *core,
		    uint8_t leg, const struct gmtp_cc_params *src)
{
	struct gmtp_cc_params p;

	if (src)
		p = *src;
	else {
		gmtp_cc_params_init(&p);
		p.rate_min = 1000;
	}
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(l, core, GMTP_CCID_CUBIC, &p,
					 leg, GMTP_CC_ROLE_TX, 0), GMTP_OK);
	gmtp_cc_leg_set_rates(l, 40000, 0, 0, 100000);
	l->ctx.priv = l->tx_priv;
	l->ctx.ops = &gmtp_ccid2_ops;
	l->ctx.media_rate = 40000;
	l->ctx.params = &l->params;
	l->selected_ccid = GMTP_CCID_CUBIC;
	l->neg_state = GMTP_CC_NEG_CONFIRMED;
	l->ops_active = &gmtp_ccid2_ops;
	gmtp_ccid2_ops.tx_init(&l->ctx, 0);
}

static void init_rx(struct gmtp_cc_leg_state *l, struct gmtp_core *core)
{
	struct gmtp_cc_params p;

	gmtp_cc_params_init(&p);
	p.rate_min = 1000;
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(l, core, GMTP_CCID_CUBIC, &p,
					 GMTP_CC_LEG_UNICAST, GMTP_CC_ROLE_RX,
					 0), GMTP_OK);
	l->ctx.priv = l->rx_priv;
	l->ctx.ops = &gmtp_ccid2_ops;
	gmtp_ccid2_ops.rx_init(&l->ctx, 0);
}

GMTP_TEST(test_ccid2_registered)
{
	struct gmtp_core *core = 0;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	GMTP_CHECK(gmtp_cc_find(core, GMTP_CCID_CUBIC) == &gmtp_ccid2_ops);
	GMTP_CHECK(gmtp_cc_allowed(core, GMTP_CCID_CUBIC));
	GMTP_CHECK(strcmp(gmtp_ccid2_ops.name, "cubic") == 0);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_icbrt64_boundaries)
{
	unsigned k;
	uint32_t n;
	uint64_t cub, p;

	GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(0), 0);
	GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(1), 1);
	GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(7), 1);
	GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(8), 2);
	GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(26), 2);
	GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(27), 3);
	GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(28), 3);
	for (k = 0; k < 64; k++) {
		uint64_t v = 1ull << k;
		uint32_t r = gmtp_cc_icbrt64(v);
		uint64_t r3, rp, rm;

		GMTP_CHECK(r == gmtp_cc_icbrt64(v));
		/* r^3 <= v < (r+1)^3, with overflow care. */
		if (r <= 2642245u) {
			if (r && r <= 2097151u) {
				r3 = (uint64_t)r * (uint64_t)r * (uint64_t)r;
				GMTP_CHECK(r3 <= v);
			}
			if (r + 1u <= 2097151u) {
				rp = (uint64_t)(r + 1u) * (uint64_t)(r + 1u) *
				     (uint64_t)(r + 1u);
				GMTP_CHECK(v < rp);
			}
		}
		if (v > 0) {
			rm = gmtp_cc_icbrt64(v - 1);
			GMTP_CHECK(rm == r || rm == r - 1);
		}
		GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(v), r);
	}
	/* Perfect cubes and their neighbours, including large n. */
	{
		static const uint32_t ns[] = {
			0, 1, 2, 3, 4, 5, 9, 10, 16, 31, 32, 33, 64, 100,
			255, 256, 1000, 1024, 4096, 10000, 65535, 65536,
			262144, 1000000, 2097151, 2097152, 2642244, 2642245
		};

		for (k = 0; k < sizeof(ns) / sizeof(ns[0]); k++) {
			n = ns[k];
			if (n > 2642245u)
				continue;
			if (n <= 2097151u) {
				cub = (uint64_t)n * (uint64_t)n * (uint64_t)n;
				GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(cub), n);
				if (cub > 0)
					GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(cub - 1),
							n ? n - 1 : 0);
				if (cub < UINT64_MAX && n > 0)
					GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(cub + 1), n);
			} else {
				/* 2642245^3 overflows uint64; 2642244^3 fits? */
				/* floor(cbrt(UINT64_MAX)) == 2642245. */
				if (n == 2642245u)
					GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(UINT64_MAX),
							2642245u);
			}
		}
	}
	GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(UINT64_MAX), 2642245u);
	/* 2642244^3 must not overflow and must invert exactly. */
	n = 2642244u;
	p = (uint64_t)n * (uint64_t)n;
	/* p * n may overflow; only check if it fits. */
	if (n && p <= UINT64_MAX / n) {
		cub = p * n;
		GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(cub), n);
		GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(cub + 1), n);
		if (cub)
			GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(cub - 1), n - 1);
	}
	(void)cub;
}

GMTP_TEST(test_cubic_curve_concave_convex)
{
	uint64_t w_max = 100ull * 1024ull; /* 100 segments */
	uint64_t w = (uint64_t)(100.0 * 0.7 * 1024.0);
	uint32_t c = GMTP_CC_CUBIC_C_Q10;
	uint64_t k, got, tu;
	double k_s, wmax_s, w0_s;
	int64_t offs;
	unsigned i;

	w = gmtp_cc_mul_q16(w_max, GMTP_CC_Q16_BETA);
	k = gmtp_ccid2_k_tu(w_max, w, c);
	wmax_s = w_max / Q10;
	w0_s = w / Q10;
	k_s = cbrt((wmax_s - w0_s) / C_REF);
	/* K in seconds vs K_tu / 1024. */
	GMTP_CHECK(rel_ok((double)k / Q10, k_s, 0.02));

	/* At t = K, W_cubic ~= W_max (offs = 0). */
	got = gmtp_ccid2_w_cubic_q10(w_max, 0, c);
	GMTP_CHECK_EQ_U(got, w_max);

	/* Concave region (t < K) and convex region (t > K). */
	for (i = 0; i <= 40; i++) {
		double t_s, wc, dt;
		int64_t off;

		t_s = k_s * (double)i / 20.0; /* 0 .. 2K */
		dt = t_s - k_s;
		if (dt > 128.0)
			dt = 128.0;
		if (dt < -128.0)
			dt = -128.0;
		wc = C_REF * dt * dt * dt + wmax_s;
		if (wc < 0)
			wc = 0;
		off = (int64_t)llround(t_s * Q10) - (int64_t)k;
		got = gmtp_ccid2_w_cubic_q10(w_max, off, c);
		GMTP_CHECK(rel_ok((double)got / Q10, wc, 0.005));
		if (i < 20)
			GMTP_CHECK(got <= w_max);
		if (i > 20)
			GMTP_CHECK(got >= w_max);
	}

	/* Time-offset clamp at 2^17 units: both sides agree after clamp. */
	offs = (int64_t)(1ull << 17);
	got = gmtp_ccid2_w_cubic_q10(w_max, offs, c);
	tu = gmtp_ccid2_w_cubic_q10(w_max, offs + 1000, c);
	GMTP_CHECK_EQ_U(got, tu);
	got = gmtp_ccid2_w_cubic_q10(w_max, -offs, c);
	tu = gmtp_ccid2_w_cubic_q10(w_max, -offs - 1000, c);
	GMTP_CHECK_EQ_U(got, tu);
}

GMTP_TEST(test_tcp_friendly_and_loss)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_params p;
	struct gmtp_cc_fb fb;
	struct gmtp_cc_metrics m;
	uint64_t w0, w1, w2, w3, now;
	uint32_t flags_saved;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	gmtp_cc_params_init(&p);
	p.rate_min = 1000;
	p.s_nominal = 1460;
	/* Disable HyStart so a loss is the only SS exit. */
	flags_saved = p.flags;
	p.flags = (flags_saved | GMTP_CC_F_FAST_CONV) & ~GMTP_CC_F_HYSTART;
	init_tx(&l, core, GMTP_CC_LEG_UNICAST, &p);
	/* Override params on the live ctx (init_tx copied p into l.params). */
	l.params.flags = p.flags;
	gmtp_ccid2_ops.tx_init(&l.ctx, 0);

	w0 = gmtp_ccid2_window_q10(&l.ctx);
	GMTP_CHECK(w0 >= 2u * 1024u);

	memset(&fb, 0, sizeof(fb));
	fb.ccid = GMTP_CCID_CUBIC;
	fb.recv_rate = 100000;
	fb.interval_us = 100000;
	fb.rtt_us = 100000;
	fb.flags = GMTP_CC_FB_ELAPSED_VALID;
	/* Grow a few RTTs in slow start, then lose. */
	now = 100000000ull;
	gmtp_ccid2_ops.on_feedback(&l.ctx, &fb, now);
	w1 = gmtp_ccid2_window_q10(&l.ctx);
	GMTP_CHECK(w1 >= w0);

	fb.flags |= GMTP_CC_FB_NEW_LOSS;
	now += 100000000ull;
	gmtp_ccid2_ops.on_feedback(&l.ctx, &fb, now);
	w2 = gmtp_ccid2_window_q10(&l.ctx);
	gmtp_ccid2_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK(m.n_cong_events >= 1);
	GMTP_CHECK_EQ_U(m.state, 3); /* CA */
	/* Multiplicative decrease: W ~= beta * W_before, at least 2 segments. */
	GMTP_CHECK(w2 <= w1);
	GMTP_CHECK(w2 >= 2u * 1024u);
	GMTP_CHECK(rel_ok((double)w2, (double)w1 * BETA_REF, 0.15) || w2 == 2u * 1024u);

	/* A second loss inside the same RTT must not reduce again. */
	now += 10000000ull; /* 10 ms << 100 ms RTT */
	gmtp_ccid2_ops.on_feedback(&l.ctx, &fb, now);
	w3 = gmtp_ccid2_window_q10(&l.ctx);
	gmtp_ccid2_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK_EQ_U(m.n_cong_events, 1);
	GMTP_CHECK_EQ_U(w3, w2);

	/* After one RTT, a new loss with fast convergence: W_max' = W*(1+b)/2. */
	fb.flags = GMTP_CC_FB_ELAPSED_VALID | GMTP_CC_FB_NEW_LOSS;
	now += 200000000ull;
	gmtp_ccid2_ops.on_feedback(&l.ctx, &fb, now);
	gmtp_ccid2_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK(m.n_cong_events >= 2);
	GMTP_CHECK(gmtp_ccid2_window_q10(&l.ctx) <= w3);
	GMTP_CHECK(gmtp_ccid2_window_q10(&l.ctx) >= 2u * 1024u);

	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_1000_steps_within_half_percent)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_params p;
	struct gmtp_cc_fb fb;
	uint64_t now, w_got;
	double W, W_max, W_est, cwnd_prior, K, t, C, beta, alpha;
	double s, rtt_s, recv, interval_s, segs, target, hi, w_cubic, dt;
	unsigned i;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	gmtp_cc_params_init(&p);
	p.rate_min = 1000;
	p.s_nominal = 1460;
	p.flags = GMTP_CC_F_FAST_CONV; /* no HyStart */
	p.cubic_c_q10 = GMTP_CC_CUBIC_C_Q10;
	p.cubic_beta_q16 = GMTP_CC_Q16_BETA;
	init_tx(&l, core, GMTP_CC_LEG_UNICAST, &p);
	l.params.flags = p.flags;
	gmtp_ccid2_ops.tx_init(&l.ctx, 0);

	memset(&fb, 0, sizeof(fb));
	fb.ccid = GMTP_CCID_CUBIC;
	fb.recv_rate = 200000;
	fb.interval_us = 100000;
	fb.rtt_us = 100000;
	fb.flags = GMTP_CC_FB_ELAPSED_VALID;

	/* One SS step then a loss, then 1000 CA steps. */
	now = 100000000ull;
	gmtp_ccid2_ops.on_feedback(&l.ctx, &fb, now);
	fb.flags |= GMTP_CC_FB_NEW_LOSS;
	now += 100000000ull;
	gmtp_ccid2_ops.on_feedback(&l.ctx, &fb, now);

	/* Seed the floating-point reference from the exact post-loss state. */
	W = (double)gmtp_ccid2_window_q10(&l.ctx) / Q10;
	W_max = (double)gmtp_ccid2_w_max_q10(&l.ctx) / Q10;
	W_est = (double)gmtp_ccid2_w_est_q10(&l.ctx) / Q10;
	cwnd_prior = W_max; /* first loss, no fast convergence */
	C = (double)GMTP_CC_CUBIC_C_Q10 / Q10;
	beta = BETA_REF;
	alpha = ALPHA_REF;
	K = (double)gmtp_ccid2_k_tu_state(&l.ctx) / Q10;
	s = l.params.s_nominal ? (double)l.params.s_nominal : 1460.0;
	if (l.ctx.mss && (double)l.ctx.mss < s)
		s = (double)l.ctx.mss;
	rtt_s = 0.1;
	recv = 200000.0;
	interval_s = 0.1;
	(void)beta;

	fb.flags = GMTP_CC_FB_ELAPSED_VALID;
	for (i = 0; i < 1000; i++) {
		now += 100000000ull;
		gmtp_ccid2_ops.on_feedback(&l.ctx, &fb, now);

		t = (double)(i + 1) * interval_s + rtt_s;
		dt = t - K;
		if (dt > 128.0)
			dt = 128.0;
		if (dt < -128.0)
			dt = -128.0;
		w_cubic = C * dt * dt * dt + W_max;
		segs = recv * interval_s / s;
		if (W_est >= cwnd_prior)
			alpha = 1.0;
		if (W > 0)
			W_est += alpha * segs / W;
		target = w_cubic > W_est ? w_cubic : W_est;
		if (target < W)
			target = W;
		hi = 1.5 * W;
		if (target > hi)
			target = hi;
		if (W > 0)
			W += segs * (target - W) / W;
	}

	w_got = gmtp_ccid2_window_q10(&l.ctx);
	GMTP_CHECK(rel_ok((double)w_got / Q10, W, 0.005));
	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_hystart_css_and_nofeedback)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_params p;
	struct gmtp_cc_fb fb;
	struct gmtp_cc_metrics m;
	uint64_t now, x0, x1;
	unsigned i, r;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	gmtp_cc_params_init(&p);
	p.rate_min = 1000;
	p.s_nominal = 1460;
	p.flags = GMTP_CC_F_FAST_CONV | GMTP_CC_F_HYSTART;
	init_tx(&l, core, GMTP_CC_LEG_UNICAST, &p);
	l.params.flags = p.flags;
	gmtp_ccid2_ops.tx_init(&l.ctx, 0);

	memset(&fb, 0, sizeof(fb));
	fb.ccid = GMTP_CCID_CUBIC;
	fb.recv_rate = 200000;
	fb.interval_us = 10000; /* 10 ms, 10 samples per 100 ms RTT */
	fb.rtt_us = 100000;
	fb.flags = GMTP_CC_FB_ELAPSED_VALID;
	now = 0;
	/* First round at a flat 100 ms RTT (establish lastRoundMinRTT). */
	for (i = 0; i < 10; i++) {
		now += 10000000ull;
		gmtp_ccid2_ops.on_feedback(&l.ctx, &fb, now);
	}
	gmtp_ccid2_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK(m.state == 1 || m.state == 2); /* still SS or just entered CSS */

	/* Second and later rounds: RTT jumps by 20 ms (> max thresh 16 ms). */
	fb.rtt_us = 120000;
	for (r = 0; r < 8; r++) {
		for (i = 0; i < 10; i++) {
			now += 10000000ull;
			gmtp_ccid2_ops.on_feedback(&l.ctx, &fb, now);
		}
	}
	gmtp_ccid2_ops.get_metrics(&l.ctx, &m);
	/* After CSS_ROUNDS of inflated RTT we must have left slow start. */
	GMTP_CHECK(m.state == 2 || m.state == 3);

	x0 = m.allowed_rate;
	now = gmtp_ccid2_ops.next_timer_ns(&l.ctx, now);
	gmtp_ccid2_ops.on_nofeedback(&l.ctx, now);
	gmtp_ccid2_ops.get_metrics(&l.ctx, &m);
	x1 = m.allowed_rate;
	GMTP_CHECK(x1 <= x0);
	GMTP_CHECK(x1 >= 1000);
	/* Early no-feedback is a no-op. */
	gmtp_ccid2_ops.on_nofeedback(&l.ctx, now - 1);
	gmtp_ccid2_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK_EQ_U(m.allowed_rate, x1);

	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_multicast_min_recv_and_any_loss)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_fb fb;
	struct gmtp_cc_metrics m;
	struct gmtp_hal_addr a0, a1;
	int s0, s1;
	uint64_t x_before;

	gmtp_addr_set_ipv4_octets(&a0, 10, 0, 0, 1);
	gmtp_addr_set_ipv4_octets(&a1, 10, 0, 0, 2);
	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	{
		struct gmtp_cc_params p;

		gmtp_cc_params_init(&p);
		p.rate_min = 1000;
		p.flags = GMTP_CC_F_FAST_CONV; /* no HyStart */
		init_tx(&l, core, GMTP_CC_LEG_MCAST, &p);
		l.params.flags = p.flags;
		gmtp_ccid2_ops.tx_init(&l.ctx, 0);
	}
	s0 = gmtp_cc_leg_reporter_add(&l, &a0, 1, 6);
	s1 = gmtp_cc_leg_reporter_add(&l, &a1, 1, 6);
	GMTP_CHECK(s0 >= 0 && s1 >= 0);
	l.slots[s0].confirmed = 1;
	l.slots[s1].confirmed = 1;

	memset(&fb, 0, sizeof(fb));
	fb.ccid = GMTP_CCID_CUBIC;
	fb.rtt_us = 100000;
	fb.interval_us = 100000;
	fb.flags = GMTP_CC_FB_ELAPSED_VALID;
	fb.recv_rate = 80000;
	fb.reporter = (uint8_t)s0;
	gmtp_cc_leg_feedback(&l, &fb, 100000000ull);
	fb.recv_rate = 20000;
	fb.reporter = (uint8_t)s1;
	gmtp_cc_leg_feedback(&l, &fb, 100000000ull);
	gmtp_ccid2_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK_EQ_U(m.limiting_reporter, (uint8_t)s1);
	x_before = m.allowed_rate;

	/* Loss at the faster reporter is still a congestion event of the leg. */
	fb.recv_rate = 80000;
	fb.reporter = (uint8_t)s0;
	fb.flags = GMTP_CC_FB_ELAPSED_VALID | GMTP_CC_FB_NEW_LOSS;
	gmtp_cc_leg_feedback(&l, &fb, 300000000ull);
	gmtp_ccid2_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK(m.n_cong_events >= 1);
	GMTP_CHECK(m.allowed_rate <= x_before);
	/* Controlling reporter remains the lowest recv_rate (s1). */
	fb.flags = GMTP_CC_FB_ELAPSED_VALID;
	fb.recv_rate = 20000;
	fb.reporter = (uint8_t)s1;
	gmtp_cc_leg_feedback(&l, &fb, 400000000ull);
	gmtp_ccid2_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK_EQ_U(m.limiting_reporter, (uint8_t)s1);

	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_legacy_transm_r_never_all_ones)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_fb fb;
	uint64_t t = 0;
	unsigned i;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	init_rx(&l, core);
	GMTP_CHECK_EQ_U(gmtp_ccid2_ops.legacy_rate(&l.ctx), 0);
	for (i = 1; i <= 8; i++) {
		t += 2000000ull;
		gmtp_ccid2_ops.on_data(&l.ctx, i, (uint32_t)(t / 1000000ull),
				       1460, 0, t);
	}
	gmtp_ccid2_ops.build_fb(&l.ctx, &fb, t);
	GMTP_CHECK(fb.legacy_rate != 0xFFFFFFFFu);
	GMTP_CHECK_EQ_U(gmtp_ccid2_ops.legacy_rate(&l.ctx), fb.legacy_rate);
	GMTP_CHECK_EQ_U(fb.ccid, GMTP_CCID_CUBIC);
	/* Open a gap; NDUPACK = 3 higher sequence numbers. */
	t += 2000000ull;
	gmtp_ccid2_ops.on_data(&l.ctx, 12, (uint32_t)(t / 1000000ull), 1460, 0, t);
	t += 2000000ull;
	gmtp_ccid2_ops.on_data(&l.ctx, 13, (uint32_t)(t / 1000000ull), 1460, 0, t);
	t += 2000000ull;
	gmtp_ccid2_ops.on_data(&l.ctx, 14, (uint32_t)(t / 1000000ull), 1460, 0, t);
	GMTP_CHECK(gmtp_ccid2_ops.fb_due(&l.ctx, t));
	gmtp_ccid2_ops.build_fb(&l.ctx, &fb, t);
	GMTP_CHECK(fb.flags & GMTP_CC_FB_NEW_LOSS);
	GMTP_CHECK(fb.legacy_rate != 0xFFFFFFFFu);
	GMTP_CHECK(fb.legacy_rate > 0);
	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_ccid2_negotiation)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state down, up;
	struct gmtp_cc_params params;
	uint8_t offer[32], sel[40], zeros[16];
	uint8_t pref[2] = { GMTP_CCID_CUBIC, GMTP_CCID_LEGACY };
	struct gmtp_cc_fb fb;
	int on, sn;

	memset(zeros, 0, sizeof(zeros));
	gmtp_cc_params_init(&params);
	params.rate_min = 1000;
	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(&down, core, GMTP_CCID_CUBIC, &params,
					 GMTP_CC_LEG_UNICAST, GMTP_CC_ROLE_RX, 0),
			GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(&up, core, GMTP_CCID_CUBIC, &params,
					 GMTP_CC_LEG_UNICAST, GMTP_CC_ROLE_TX, 0),
			GMTP_OK);
	gmtp_cc_leg_set_pref(&down, pref, 2, 0);
	gmtp_cc_leg_set_pref(&up, pref, 2, 0);
	gmtp_cc_leg_set_rates(&down, 40000, 0, 0, 0);
	gmtp_cc_leg_set_rates(&up, 40000, 0, 20000, 8000);
	gmtp_cc_leg_set_ids(&up, zeros, zeros);
	on = gmtp_cc_leg_build_offer(&down, offer, sizeof(offer));
	GMTP_CHECK(on > 0);
	sn = gmtp_cc_leg_on_offer(&up, offer, (size_t)on, zeros, sel, sizeof(sel));
	GMTP_CHECK(sn > 0);
	GMTP_CHECK_EQ_U(gmtp_cc_leg_on_select(&down, sel, (size_t)sn, zeros),
			GMTP_OK);
	GMTP_CHECK_EQ_U(down.selected_ccid, GMTP_CCID_CUBIC);
	GMTP_CHECK_EQ_U(up.neg_state, GMTP_CC_NEG_SELECTED);
	GMTP_CHECK_EQ_U(up.ops_active->ccid, GMTP_CCID_LEGACY);
	memset(&fb, 0, sizeof(fb));
	fb.ccid = GMTP_CCID_CUBIC;
	fb.recv_rate = 18000;
	fb.rtt_us = 8000;
	gmtp_cc_leg_on_ack_feedback(&up, &fb, 18000, 1000);
	GMTP_CHECK_EQ_U(up.neg_state, GMTP_CC_NEG_CONFIRMED);
	GMTP_CHECK_EQ_U(up.ops_active->ccid, GMTP_CCID_CUBIC);
	GMTP_CHECK(strcmp(up.ops_active->name, "cubic") == 0);
	gmtp_cc_leg_destroy(&down);
	gmtp_cc_leg_destroy(&up);
	gmtp_core_destroy(core);
}

int main(void)
{
	GMTP_RUN(test_ccid2_registered);
	GMTP_RUN(test_icbrt64_boundaries);
	GMTP_RUN(test_cubic_curve_concave_convex);
	GMTP_RUN(test_tcp_friendly_and_loss);
	GMTP_RUN(test_1000_steps_within_half_percent);
	GMTP_RUN(test_hystart_css_and_nofeedback);
	GMTP_RUN(test_multicast_min_recv_and_any_loss);
	GMTP_RUN(test_legacy_transm_r_never_all_ones);
	GMTP_RUN(test_ccid2_negotiation);
	return GMTP_TEST_SUMMARY();
}
