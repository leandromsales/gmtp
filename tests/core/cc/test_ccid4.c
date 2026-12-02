/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Unit tests for CCID-4 lowlat (#142 / Sections 5.5, 9.2, 11.1 items 8
 * and 10, 11.2).
 */
#include "gmtp_test.h"
#include "gmtp_hal_mock.h"
#include "gmtp/core.h"
#include "gmtp/cc.h"
#include "gmtp/addr.h"

#include <math.h>
#include <string.h>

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
		p.rate_min = 100000;
		p.rate_max = 4000000;
	}
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(l, core, GMTP_CCID_LOWLAT, &p,
					 leg, GMTP_CC_ROLE_TX, 0), GMTP_OK);
	gmtp_cc_leg_set_rates(l, 1000000, 0, 100000, 100000);
	l->ctx.priv = l->tx_priv;
	l->ctx.ops = &gmtp_ccid4_ops;
	l->ctx.media_rate = 1000000;
	l->ctx.start_rate = 100000;
	l->ctx.start_srtt_us = 100000;
	l->ctx.params = &l->params;
	l->selected_ccid = GMTP_CCID_LOWLAT;
	l->neg_state = GMTP_CC_NEG_CONFIRMED;
	l->ops_active = &gmtp_ccid4_ops;
	gmtp_ccid4_ops.tx_init(&l->ctx, 0);
}

static void init_rx(struct gmtp_cc_leg_state *l, struct gmtp_core *core,
		    uint8_t ecn)
{
	struct gmtp_cc_params p;

	gmtp_cc_params_init(&p);
	p.rate_min = 100000;
	p.rate_max = 4000000;
	p.ecn = ecn;
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(l, core, GMTP_CCID_LOWLAT, &p,
					 GMTP_CC_LEG_UNICAST, GMTP_CC_ROLE_RX,
					 0), GMTP_OK);
	l->ctx.priv = l->rx_priv;
	l->ctx.ops = &gmtp_ccid4_ops;
	l->params.ecn = ecn;
	gmtp_ccid4_ops.rx_init(&l->ctx, 0);
}

static void fb_fill(struct gmtp_cc_fb *fb, uint64_t recv, uint32_t rtt_us,
		    uint32_t interval_us, uint32_t x_curr, uint32_t qdelay,
		    uint8_t rmode)
{
	memset(fb, 0, sizeof(*fb));
	fb->ccid = GMTP_CCID_LOWLAT;
	fb->recv_rate = recv;
	fb->rtt_us = rtt_us;
	fb->interval_us = interval_us;
	fb->qdelay_us = x_curr;
	fb->qdelay_raw_us = qdelay;
	fb->recv_pkts = 50;
	fb->flags = (uint16_t)(GMTP_CC_FB_NADA_X | GMTP_CC_FB_DELAY_VALID |
			       GMTP_CC_FB_ELAPSED_VALID);
	if (rmode)
		fb->flags |= GMTP_CC_FB_RMODE;
}

GMTP_TEST(test_ccid4_registered)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_params p;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	GMTP_CHECK(gmtp_cc_find(core, GMTP_CCID_LOWLAT) == &gmtp_ccid4_ops);
	GMTP_CHECK(gmtp_cc_allowed(core, GMTP_CCID_LOWLAT));
	GMTP_CHECK(strcmp(gmtp_ccid4_ops.name, "lowlat") == 0);
	GMTP_CHECK_EQ_U(gmtp_ccid4_ops.ccid, GMTP_CCID_LOWLAT);
	GMTP_CHECK(gmtp_ccid4_ops.flags & GMTP_CC_OPS_F_MCAST_OK);
	GMTP_CHECK(gmtp_ccid4_ops.flags & GMTP_CC_OPS_F_NEEDS_OWD);
	gmtp_cc_params_init(&p);
	GMTP_CHECK_EQ_U(gmtp_ccid4_ops.validate_params(&p, 0, 0), GMTP_EINVAL);
	p.rate_min = 1000;
	GMTP_CHECK_EQ_U(gmtp_ccid4_ops.validate_params(&p, 0, 0), GMTP_EINVAL);
	p.rate_max = 4000000;
	GMTP_CHECK_EQ_U(gmtp_ccid4_ops.validate_params(&p, 0, 0), GMTP_OK);
	p.rate_max = 0;
	GMTP_CHECK_EQ_U(gmtp_ccid4_ops.validate_params(&p, 0, 8000000), GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_ccid4_ops.validate_params(&p, 1000000, 0), GMTP_OK);
	p.ecn = 3;
	GMTP_CHECK_EQ_U(gmtp_ccid4_ops.validate_params(&p, 1000000, 0),
			GMTP_EINVAL);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_exp_table_error)
{
	unsigned i;

	for (i = 0; i <= 128; i++) {
		double x = (double)i / 16.0;
		double ref = (i >= 128) ? 0.0 : exp(-x);
		double got = (double)gmtp_cc_exp_neg_q16(i * 4096u) / 65536.0;

		GMTP_CHECK(fabs(got - ref) < 0.001);
	}
	/* Mid-step interpolation, x = 0.5 + 1/32. */
	{
		uint32_t xq = 32768u + 2048u;
		double ref = exp(-(0.5 + 1.0 / 32.0));
		double got = (double)gmtp_cc_exp_neg_q16(xq) / 65536.0;

		GMTP_CHECK(fabs(got - ref) < 0.001);
	}
	GMTP_CHECK_EQ_U(gmtp_cc_exp_neg_q16(8u * 65536u), 0);
}

static double nada_gradual_ref(double r_ref, double x_curr, double x_prev,
			       double rmax, double xref, double delta)
{
	const double tau = 0.5, kappa = 0.5, eta = 2.0;
	double x_offset, x_diff;

	if (r_ref <= 0.0)
		return 0.0;
	x_offset = x_curr - xref * rmax / r_ref;
	x_diff = x_curr - x_prev;
	r_ref = r_ref - kappa * (delta / tau) * (x_offset / tau) * r_ref
		- kappa * eta * (x_diff / tau) * r_ref;
	if (r_ref < 0.0)
		return 0.0;
	return r_ref;
}

GMTP_TEST(test_r_ref_within_one_percent)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_fb fb;
	double ref, xref = 0.010, rmax = 4000000.0, delta = 0.100;
	double x_curr, x_prev;
	uint64_t now = 0;
	unsigned i;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	init_tx(&l, core, GMTP_CC_LEG_UNICAST, 0);
	/* Start from the same seeded r_ref (start_rate = 100000). */
	ref = (double)gmtp_ccid4_r_ref(&l.ctx);
	GMTP_CHECK(rel_ok(ref, 100000.0, 0.01));

	x_curr = 0.020;
	x_prev = 0.020;
	for (i = 0; i < 1000; i++) {
		/* Gentle oscillation of the congestion signal around XREF. */
		x_curr = 0.010 + 0.004 * sin((double)i * 0.05);
		fb_fill(&fb, 800000, 100000, 100000,
			(uint32_t)(x_curr * 1000000.0 + 0.5),
			(uint32_t)(x_curr * 1000000.0 + 0.5), 1);
		fb.recv_pkts = 80;
		now += 100000000ull;
		gmtp_ccid4_ops.on_feedback(&l.ctx, &fb, now);
		if (i == 0)
			x_prev = x_curr;
		ref = nada_gradual_ref(ref, x_curr, x_prev, rmax, xref, delta);
		if (ref < 100000.0)
			ref = 100000.0;
		if (ref > 4000000.0)
			ref = 4000000.0;
		x_prev = x_curr;
	}
	GMTP_CHECK(rel_ok((double)gmtp_ccid4_r_ref(&l.ctx), ref, 0.01));
	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_qdelay_buildup_and_drain)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_fb fb;
	uint64_t t;
	uint32_t now_ms, ts, i, built, drained;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	init_rx(&l, core, 0);

	/* Establish a 10 ms base delay (now_ms - tstamp). */
	for (i = 0; i < 20; i++) {
		now_ms = 10000 + i;
		ts = now_ms - 10;
		t = (uint64_t)now_ms * 1000000ull;
		gmtp_ccid4_ops.on_data(&l.ctx, i + 1, ts, 1000, 0, t);
	}
	gmtp_ccid4_ops.build_fb(&l.ctx, &fb, t);
	GMTP_CHECK(fb.flags & GMTP_CC_FB_NADA_X);
	GMTP_CHECK_EQ_U(fb.ccid, GMTP_CCID_LOWLAT);
	GMTP_CHECK(fb.qdelay_raw_us <= 2000);

	/* Build a 40 ms standing queue over 200 ms (clears DFILT). */
	for (i = 0; i < 200; i++) {
		now_ms = 10020 + i;
		ts = now_ms - 50; /* 50 ms OWD, base 10 ms => 40 ms qdelay */
		t = (uint64_t)now_ms * 1000000ull;
		gmtp_ccid4_ops.on_data(&l.ctx, 21 + i, ts, 1000, 0, t);
	}
	built = gmtp_ccid4_qdelay_us(&l.ctx);
	GMTP_CHECK(built >= 30000 && built <= 50000);
	gmtp_ccid4_ops.build_fb(&l.ctx, &fb, t);
	GMTP_CHECK(fb.flags & GMTP_CC_FB_RMODE);
	GMTP_CHECK(fb.qdelay_us >= fb.qdelay_raw_us);

	/* Drain back to the base delay; after 120 ms DFILT must follow. */
	for (i = 0; i < 200; i++) {
		now_ms = 10220 + i;
		ts = now_ms - 10;
		t = (uint64_t)now_ms * 1000000ull;
		gmtp_ccid4_ops.on_data(&l.ctx, 221 + i, ts, 1000, 0, t);
	}
	drained = gmtp_ccid4_qdelay_us(&l.ctx);
	GMTP_CHECK(drained <= 2000);
	gmtp_ccid4_ops.build_fb(&l.ctx, &fb, t);
	GMTP_CHECK((fb.flags & GMTP_CC_FB_RMODE) == 0);

	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_l4s_ce_fraction_reduces_rate)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_params p;
	struct gmtp_cc_fb fb;
	uint64_t now = 0, before, after;
	unsigned i;

	gmtp_cc_params_init(&p);
	p.rate_min = 100000;
	p.rate_max = 4000000;
	p.ecn = 2;
	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	init_tx(&l, core, GMTP_CC_LEG_UNICAST, &p);
	l.params.ecn = 2;
	l.ctx.start_rate = 1000000;
	gmtp_ccid4_ops.tx_init(&l.ctx, 0);
	GMTP_CHECK_EQ_U(gmtp_ccid4_r_ref(&l.ctx), 1000000);

	/* A few CE-free feedbacks so alpha starts from zero. */
	fb_fill(&fb, 800000, 100000, 100000, 10000, 2000, 1);
	fb.recv_pkts = 40;
	fb.ce_pkts = 0;
	now += 100000000ull;
	gmtp_ccid4_ops.on_feedback(&l.ctx, &fb, now);
	before = gmtp_ccid4_r_ref(&l.ctx);

	/* Half of the packets marked CE: F = 0.5, alpha climbs toward 0.5. */
	fb.ce_pkts = 20;
	fb.flags |= GMTP_CC_FB_ECN_VALID;
	for (i = 0; i < 8; i++) {
		now += 100000000ull; /* one RTT */
		gmtp_ccid4_ops.on_feedback(&l.ctx, &fb, now);
	}
	after = gmtp_ccid4_r_ref(&l.ctx);
	GMTP_CHECK(gmtp_ccid4_alpha_q16(&l.ctx) > 0);
	GMTP_CHECK(after < before);
	GMTP_CHECK(!gmtp_ccid4_classic_detected(&l.ctx));
	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_classic_ecn_detector)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_params p;
	struct gmtp_cc_fb fb;
	struct gmtp_cc_metrics m;
	uint64_t now = 0;
	unsigned i;

	gmtp_cc_params_init(&p);
	p.rate_min = 100000;
	p.rate_max = 4000000;
	p.ecn = 2;
	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);

	/* Detection: 8 CE feedbacks with d_queue >= QDET = 5 ms. */
	init_tx(&l, core, GMTP_CC_LEG_UNICAST, &p);
	l.params.ecn = 2;
	gmtp_ccid4_ops.tx_init(&l.ctx, 0);
	fb_fill(&fb, 800000, 100000, 100000, 20000, 8000, 1);
	fb.ce_pkts = 4;
	fb.recv_pkts = 40;
	fb.flags |= GMTP_CC_FB_ECN_VALID;
	for (i = 0; i < 8; i++) {
		now += 100000000ull;
		gmtp_ccid4_ops.on_feedback(&l.ctx, &fb, now);
	}
	GMTP_CHECK(gmtp_ccid4_classic_detected(&l.ctx));
	gmtp_ccid4_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK(m.flags & GMTP_CC_MET_F_L4S_CLASSIC);
	gmtp_cc_leg_destroy(&l);

	/* Release: CE+high samples age out of the 2 s window before 8. */
	init_tx(&l, core, GMTP_CC_LEG_UNICAST, &p);
	l.params.ecn = 2;
	gmtp_ccid4_ops.tx_init(&l.ctx, 0);
	now = 0;
	fb_fill(&fb, 800000, 100000, 100000, 20000, 8000, 1);
	fb.ce_pkts = 4;
	fb.recv_pkts = 40;
	fb.flags |= GMTP_CC_FB_ECN_VALID;
	for (i = 0; i < 4; i++) {
		now += 100000000ull;
		gmtp_ccid4_ops.on_feedback(&l.ctx, &fb, now);
	}
	/* Advance more than 2 s with CE-free, low-delay feedback. */
	fb.ce_pkts = 0;
	fb.qdelay_raw_us = 1000;
	fb.flags = (uint16_t)(fb.flags & ~GMTP_CC_FB_ECN_VALID);
	for (i = 0; i < 12; i++) {
		now += 250000000ull;
		gmtp_ccid4_ops.on_feedback(&l.ctx, &fb, now);
	}
	GMTP_CHECK(!gmtp_ccid4_classic_detected(&l.ctx));
	/* Four more CE+high is still below the 8-sample threshold. */
	fb.ce_pkts = 4;
	fb.qdelay_raw_us = 8000;
	fb.flags |= GMTP_CC_FB_ECN_VALID;
	for (i = 0; i < 4; i++) {
		now += 100000000ull;
		gmtp_ccid4_ops.on_feedback(&l.ctx, &fb, now);
	}
	GMTP_CHECK(!gmtp_ccid4_classic_detected(&l.ctx));
	gmtp_cc_leg_destroy(&l);

	/* L4S-only trace: many CE marks at a shallow queue, no detection. */
	init_tx(&l, core, GMTP_CC_LEG_UNICAST, &p);
	l.params.ecn = 2;
	gmtp_ccid4_ops.tx_init(&l.ctx, 0);
	now = 0;
	fb_fill(&fb, 800000, 100000, 100000, 2000, 1000, 0);
	fb.ce_pkts = 10;
	fb.recv_pkts = 40;
	fb.flags |= GMTP_CC_FB_ECN_VALID;
	for (i = 0; i < 20; i++) {
		now += 100000000ull;
		gmtp_ccid4_ops.on_feedback(&l.ctx, &fb, now);
	}
	GMTP_CHECK(!gmtp_ccid4_classic_detected(&l.ctx));
	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_reno_safe_loss_response)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_params p;
	struct gmtp_cc_fb fb;
	uint64_t now = 0, before, after;

	gmtp_cc_params_init(&p);
	p.rate_min = 100000;
	p.rate_max = 4000000;
	p.ecn = 2;
	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	init_tx(&l, core, GMTP_CC_LEG_UNICAST, &p);
	l.params.ecn = 2;
	l.ctx.start_rate = 1000000;
	gmtp_ccid4_ops.tx_init(&l.ctx, 0);

	fb_fill(&fb, 800000, 100000, 100000, 10000, 2000, 1);
	fb.ce_pkts = 0;
	now += 100000000ull;
	gmtp_ccid4_ops.on_feedback(&l.ctx, &fb, now);
	before = gmtp_ccid4_r_ref(&l.ctx);

	fb.flags |= GMTP_CC_FB_NEW_LOSS;
	fb.lost_pkts = 2;
	fb.loss_event_rate_ppm = 10000; /* 1 %, below the GCC decrease band */
	now += 100000000ull;
	gmtp_ccid4_ops.on_feedback(&l.ctx, &fb, now);
	after = gmtp_ccid4_r_ref(&l.ctx);
	/* r_ref *= 0.7, with NADA also applied; must drop by a clear margin. */
	GMTP_CHECK(after < before);
	GMTP_CHECK(after * 100 <= before * 85);
	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_multicast_max_x_curr_and_max_p)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_fb fb;
	struct gmtp_cc_metrics m;
	struct gmtp_hal_addr a0, a1;
	int s0, s1;

	gmtp_addr_set_ipv4_octets(&a0, 10, 0, 0, 1);
	gmtp_addr_set_ipv4_octets(&a1, 10, 0, 0, 2);
	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	init_tx(&l, core, GMTP_CC_LEG_MCAST, 0);
	s0 = gmtp_cc_leg_reporter_add(&l, &a0, 1, 6);
	s1 = gmtp_cc_leg_reporter_add(&l, &a1, 1, 6);
	GMTP_CHECK(s0 >= 0 && s1 >= 0);
	l.slots[s0].confirmed = 1;
	l.slots[s1].confirmed = 1;

	/* s1 has the larger x_curr and is the controlling reporter. */
	fb_fill(&fb, 800000, 100000, 100000, 8000, 4000, 1);
	fb.reporter = (uint8_t)s0;
	fb.loss_event_rate_ppm = 0;
	gmtp_cc_leg_feedback(&l, &fb, 100000000ull);
	fb_fill(&fb, 400000, 100000, 100000, 25000, 20000, 1);
	fb.reporter = (uint8_t)s1;
	fb.loss_event_rate_ppm = 0;
	gmtp_cc_leg_feedback(&l, &fb, 100000000ull);
	gmtp_ccid4_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK_EQ_U(m.limiting_reporter, (uint8_t)s1);
	GMTP_CHECK_EQ_U(gmtp_ccid4_x_curr(&l.ctx), 25000);

	/* Loss on the non-controlling reporter still feeds the GCC bound. */
	fb_fill(&fb, 800000, 100000, 100000, 8000, 4000, 1);
	fb.reporter = (uint8_t)s0;
	fb.loss_event_rate_ppm = 150000; /* 15 %: A_s must decrease */
	fb.lost_pkts = 15;
	fb.recv_pkts = 100;
	gmtp_cc_leg_feedback(&l, &fb, 200000000ull);
	GMTP_CHECK(gmtp_ccid4_a_s(&l.ctx) < 4000000);
	gmtp_ccid4_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK_EQ_U(m.limiting_reporter, (uint8_t)s1);
	GMTP_CHECK(m.loss_ppm >= 150000);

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
	init_rx(&l, core, 0);
	GMTP_CHECK_EQ_U(gmtp_ccid4_ops.legacy_rate(&l.ctx), 0);
	for (i = 1; i <= 8; i++) {
		t += 2000000ull;
		gmtp_ccid4_ops.on_data(&l.ctx, i, (uint32_t)(t / 1000000ull),
				       1460, 0, t);
	}
	gmtp_ccid4_ops.build_fb(&l.ctx, &fb, t);
	GMTP_CHECK(fb.legacy_rate != 0xFFFFFFFFu);
	GMTP_CHECK_EQ_U(gmtp_ccid4_ops.legacy_rate(&l.ctx), fb.legacy_rate);
	GMTP_CHECK_EQ_U(fb.ccid, GMTP_CCID_LOWLAT);
	GMTP_CHECK(fb.recv_rate > 0);
	GMTP_CHECK(fb.flags & GMTP_CC_FB_NADA_X);
	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_start_rate_handover_and_floor)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_metrics m;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	init_tx(&l, core, GMTP_CC_LEG_UNICAST, 0);
	/* start_rate was 100000, rate_min 100000, media_rate/4 = 250000
	 * is not used because rate_min is set. */
	GMTP_CHECK_EQ_U(gmtp_ccid4_r_ref(&l.ctx), 100000);
	gmtp_ccid4_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK(m.pacing_rate >= 100000);
	GMTP_CHECK(m.allowed_rate >= 100000);
	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_ccid4_negotiation)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state down, up;
	struct gmtp_cc_params params;
	uint8_t offer[32], sel[40], zeros[16];
	uint8_t pref[2] = { GMTP_CCID_LOWLAT, GMTP_CCID_LEGACY };
	struct gmtp_cc_fb fb;
	int on, sn;

	memset(zeros, 0, sizeof(zeros));
	gmtp_cc_params_init(&params);
	params.rate_min = 1000;
	params.rate_max = 4000000;
	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(&down, core, GMTP_CCID_LOWLAT, &params,
					 GMTP_CC_LEG_UNICAST, GMTP_CC_ROLE_RX, 0),
			GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(&up, core, GMTP_CCID_LOWLAT, &params,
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
	GMTP_CHECK_EQ_U(down.selected_ccid, GMTP_CCID_LOWLAT);
	GMTP_CHECK_EQ_U(up.neg_state, GMTP_CC_NEG_SELECTED);
	GMTP_CHECK_EQ_U(up.ops_active->ccid, GMTP_CCID_LEGACY);
	memset(&fb, 0, sizeof(fb));
	fb.ccid = GMTP_CCID_LOWLAT;
	fb.recv_rate = 18000;
	fb.rtt_us = 8000;
	fb.flags = GMTP_CC_FB_NADA_X;
	fb.qdelay_us = 10000;
	gmtp_cc_leg_on_ack_feedback(&up, &fb, 18000, 1000);
	GMTP_CHECK_EQ_U(up.neg_state, GMTP_CC_NEG_CONFIRMED);
	GMTP_CHECK_EQ_U(up.ops_active->ccid, GMTP_CCID_LOWLAT);
	GMTP_CHECK(strcmp(up.ops_active->name, "lowlat") == 0);
	gmtp_cc_leg_destroy(&down);
	gmtp_cc_leg_destroy(&up);
	gmtp_core_destroy(core);
}

int main(void)
{
	GMTP_RUN(test_ccid4_registered);
	GMTP_RUN(test_exp_table_error);
	GMTP_RUN(test_r_ref_within_one_percent);
	GMTP_RUN(test_qdelay_buildup_and_drain);
	GMTP_RUN(test_l4s_ce_fraction_reduces_rate);
	GMTP_RUN(test_classic_ecn_detector);
	GMTP_RUN(test_reno_safe_loss_response);
	GMTP_RUN(test_multicast_max_x_curr_and_max_p);
	GMTP_RUN(test_legacy_transm_r_never_all_ones);
	GMTP_RUN(test_start_rate_handover_and_floor);
	GMTP_RUN(test_ccid4_negotiation);
	return GMTP_TEST_SUMMARY();
}
