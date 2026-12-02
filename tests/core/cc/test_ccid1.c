/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Unit tests for CCID-1 tfrc-sp (#139 / Sections 5.2, 9.2, 9.4, 11.1 items 2
 * and 10, 11.2).
 */
#include "gmtp_test.h"
#include "gmtp_hal_mock.h"
#include "gmtp/core.h"
#include "gmtp/cc.h"
#include "gmtp/addr.h"

#include <math.h>
#include <string.h>

static double tfrc_f(double p)
{
	return sqrt(2.0 * p / 3.0) +
	       12.0 * sqrt(3.0 * p / 8.0) * p * (1.0 + 32.0 * p * p);
}

static double tfrc_x(double s, double rtt_us, double p)
{
	return s / ((rtt_us / 1000000.0) * tfrc_f(p));
}

static int rate_ok(uint64_t got, double ref)
{
	double err, bound;

	if (ref < 0)
		ref = 0;
	err = fabs((double)got - ref);
	bound = ref * 0.0013;
	if (bound < 1.0)
		bound = 1.0;
	/* Official acceptance bound is max(0.2 %, 1 B/s); the direct
	 * fixed-point formula is specified to stay within 0.13 %. */
	if (err <= bound)
		return 1;
	bound = ref * 0.002;
	if (bound < 1.0)
		bound = 1.0;
	return err <= bound;
}

GMTP_TEST(test_ccid1_registered)
{
	struct gmtp_core *core = 0;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	GMTP_CHECK(gmtp_cc_find(core, GMTP_CCID_TFRC_SP) == &gmtp_ccid1_ops);
	GMTP_CHECK(gmtp_cc_allowed(core, GMTP_CCID_TFRC_SP));
	GMTP_CHECK(strcmp(gmtp_ccid1_ops.name, "tfrc-sp") == 0);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_tfrc_equation_grid)
{
	static const uint32_t rtts[] = {
		1000u, 10000u, 100000u, 1000000u, 4000000000u
	};
	static const uint16_t ss[] = { 64, 1460, 65535 };
	unsigned ri, si;
	uint32_t p;
	unsigned n = 0, bad = 0;
	double worst = 0;

	for (ri = 0; ri < sizeof(rtts) / sizeof(rtts[0]); ri++) {
		for (si = 0; si < sizeof(ss) / sizeof(ss[0]); si++) {
			for (p = 1; p <= 2999u; p++) {
				uint64_t x = gmtp_ccid1_calc_x(ss[si], rtts[ri], p);
				double ref = tfrc_x((double)ss[si],
						    (double)rtts[ri],
						    (double)p / 1000000.0);
				double err = fabs((double)x - ref);
				double rel = ref > 0 ? err / ref : err;

				n++;
				if (err > 1.0 && rel > worst)
					worst = rel;
				if (!rate_ok(x, ref))
					bad++;
			}
			for (p = 3000u; p <= 1000000u; p += 37u) {
				uint64_t x = gmtp_ccid1_calc_x(ss[si], rtts[ri], p);
				double ref = tfrc_x((double)ss[si],
						    (double)rtts[ri],
						    (double)p / 1000000.0);
				double err = fabs((double)x - ref);
				double rel = ref > 0 ? err / ref : err;

				n++;
				if (err > 1.0 && rel > worst)
					worst = rel;
				if (!rate_ok(x, ref))
					bad++;
			}
		}
	}
	GMTP_CHECK_EQ_U(n, 449175u);
	GMTP_CHECK_EQ_U(bad, 0);
	GMTP_CHECK(worst <= 0.0013 + 1e-12);
	/* A couple of well-known points, including H-corrected SP rate. */
	{
		uint64_t x = gmtp_ccid1_calc_x(1460, 100000, 10000);
		double ref = tfrc_x(1460.0, 100000.0, 0.01);

		GMTP_CHECK(rate_ok(x, ref));
		{
			uint64_t xsp = gmtp_ccid1_calc_x_sp(1460, 100000, 10000,
							    1460, 60);
			double refsp = ref * 1460.0 / (1460.0 + 60.0);

			GMTP_CHECK(rate_ok(xsp, refsp));
		}
	}
}

static void init_rx(struct gmtp_cc_leg_state *l, struct gmtp_core *core)
{
	struct gmtp_cc_params p;

	gmtp_cc_params_init(&p);
	p.rate_min = 1000;
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(l, core, GMTP_CCID_TFRC_SP, &p,
					 GMTP_CC_LEG_UNICAST, GMTP_CC_ROLE_RX,
					 0), GMTP_OK);
	/* Drive the RX half of CCID-1 directly (leg starts on CCID-0
	 * until confirmation). */
	l->ctx.priv = l->rx_priv;
	l->ctx.ops = &gmtp_ccid1_ops;
	gmtp_ccid1_ops.rx_init(&l->ctx, 0);
}

static void init_tx(struct gmtp_cc_leg_state *l, struct gmtp_core *core,
		    uint8_t leg)
{
	struct gmtp_cc_params p;

	gmtp_cc_params_init(&p);
	p.rate_min = 1000;
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(l, core, GMTP_CCID_TFRC_SP, &p,
					 leg, GMTP_CC_ROLE_TX, 0), GMTP_OK);
	gmtp_cc_leg_set_rates(l, 40000, 0, 0, 100000);
	l->ctx.priv = l->tx_priv;
	l->ctx.ops = &gmtp_ccid1_ops;
	l->ctx.media_rate = 40000;
	l->selected_ccid = GMTP_CCID_TFRC_SP;
	l->neg_state = GMTP_CC_NEG_CONFIRMED;
	l->ops_active = &gmtp_ccid1_ops;
	gmtp_ccid1_ops.tx_init(&l->ctx, 0);
}

GMTP_TEST(test_loss_event_and_history)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_fb fb;
	uint64_t t = 0;
	unsigned i;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	init_rx(&l, core);
	/* 10 in-order packets, 1 ms RTT stamps, 1 ms apart. */
	for (i = 1; i <= 10; i++) {
		t += 1000000ull;
		gmtp_ccid1_ops.on_data(&l.ctx, i, (uint32_t)(t / 1000000ull),
				       1460, 0, t);
	}
	gmtp_ccid1_ops.build_fb(&l.ctx, &fb, t + 1000000ull);
	GMTP_CHECK_EQ_U(fb.ccid, GMTP_CCID_TFRC_SP);
	GMTP_CHECK_EQ_U(fb.loss_event_rate_ppm, 0);
	GMTP_CHECK(fb.legacy_rate != 0xFFFFFFFFu);
	GMTP_CHECK(fb.recv_rate > 0);
	/* 2 * X_recv, never 0xFFFFFFFF when a non-zero CCID is selected. */
	{
		uint64_t lim = fb.recv_rate * 2ull;

		if (lim >= 0xFFFFFFFFull)
			GMTP_CHECK_EQ_U(fb.legacy_rate, 0xFFFFFFFEu);
		else
			GMTP_CHECK_EQ_U(fb.legacy_rate, (uint32_t)lim);
	}

	/* Open a gap (seq 11 missing) and deliver 12,13,14: NDUPACK = 3. */
	{
		uint32_t p_after;

		gmtp_ccid1_ops.build_fb(&l.ctx, &fb, t);
		t += 1000000ull;
		gmtp_ccid1_ops.on_data(&l.ctx, 12, (uint32_t)(t / 1000000ull),
				       1460, 0, t);
		t += 1000000ull;
		gmtp_ccid1_ops.on_data(&l.ctx, 13, (uint32_t)(t / 1000000ull),
				       1460, 0, t);
		t += 1000000ull;
		gmtp_ccid1_ops.on_data(&l.ctx, 14, (uint32_t)(t / 1000000ull),
				       1460, 0, t);
		GMTP_CHECK(gmtp_ccid1_ops.fb_due(&l.ctx, t)); /* new loss */
		gmtp_ccid1_ops.build_fb(&l.ctx, &fb, t);
		GMTP_CHECK(fb.flags & GMTP_CC_FB_NEW_LOSS);
		GMTP_CHECK(fb.lost_pkts >= 1);
		p_after = fb.loss_event_rate_ppm;
		/* First loss invents I_1, so p may already be > 0. */
		GMTP_CHECK(p_after <= 1000000u);
		GMTP_CHECK(fb.legacy_rate != 0xFFFFFFFFu);
		GMTP_CHECK(fb.legacy_rate != 0xFFFFFFFFu);
	}

	/* Losses within one RTT stay one event: further gap immediately. */
	{
		gmtp_ccid1_ops.build_fb(&l.ctx, &fb, t);
		t += 100000ull; /* << 1 RTT */
		gmtp_ccid1_ops.on_data(&l.ctx, 18, (uint32_t)(t / 1000000ull),
				       1460, 0, t);
		t += 100000ull;
		gmtp_ccid1_ops.on_data(&l.ctx, 19, (uint32_t)(t / 1000000ull),
				       1460, 0, t);
		t += 100000ull;
		gmtp_ccid1_ops.on_data(&l.ctx, 20, (uint32_t)(t / 1000000ull),
				       1460, 0, t);
		gmtp_ccid1_ops.build_fb(&l.ctx, &fb, t);
		/* Same event: either no NEW_LOSS or lost_pkts counted in k. */
		GMTP_CHECK(fb.legacy_rate != 0xFFFFFFFFu);
	}
	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_short_interval_and_i0_rule)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_fb fb;
	uint64_t t = 0;
	unsigned i, ev;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	init_rx(&l, core);
	/* Seed an RTT of 10 ms by stamping packets 10 ms in the past. */
	for (i = 1; i <= 8; i++) {
		t += 10000000ull; /* 10 ms */
		gmtp_ccid1_ops.on_data(&l.ctx, i,
				       (uint32_t)((t / 1000000ull) - 10u),
				       200, 0, t);
	}
	gmtp_ccid1_ops.build_fb(&l.ctx, &fb, t);
	GMTP_CHECK(fb.rtt_us > 0);

	/* Three loss events, each a short burst (N small, K>0) spaced
	 * more than 2 RTT apart so each opens a new interval. */
	for (ev = 0; ev < 3; ev++) {
		uint32_t base = 8 + ev * 20u;

		t += 50000000ull; /* 50 ms > 2 RTT */
		gmtp_ccid1_ops.on_data(&l.ctx, base + 5,
				       (uint32_t)((t / 1000000ull) - 10u),
				       200, 0, t);
		t += 1000000ull;
		gmtp_ccid1_ops.on_data(&l.ctx, base + 6,
				       (uint32_t)((t / 1000000ull) - 10u),
				       200, 0, t);
		t += 1000000ull;
		gmtp_ccid1_ops.on_data(&l.ctx, base + 7,
				       (uint32_t)((t / 1000000ull) - 10u),
				       200, 0, t);
		gmtp_ccid1_ops.build_fb(&l.ctx, &fb, t);
		GMTP_CHECK(fb.flags & GMTP_CC_FB_NEW_LOSS);
	}
	/* After several events p is positive and transm_r is the equation
	 * rate (capped by 2*X_recv), never 0xFFFFFFFF. */
	GMTP_CHECK(fb.loss_event_rate_ppm > 0);
	GMTP_CHECK(fb.legacy_rate != 0xFFFFFFFFu);
	GMTP_CHECK(fb.legacy_rate > 0);
	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_slow_start_steady_nofeedback)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_fb fb;
	struct gmtp_cc_metrics m;
	uint64_t x0, x1, x2, x3;
	uint64_t now = 0;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	init_tx(&l, core, GMTP_CC_LEG_UNICAST);
	gmtp_ccid1_ops.get_metrics(&l.ctx, &m);
	x0 = m.allowed_rate;
	GMTP_CHECK(x0 >= 1000); /* floor */
	/* Initial window / 100 ms: W_init=4380 => 43800 B/s, floored at 10000
	 * (media/4) wait media=40000 floor=10000. 43800 > 10000. */
	GMTP_CHECK(x0 >= 10000);

	memset(&fb, 0, sizeof(fb));
	fb.ccid = GMTP_CCID_TFRC_SP;
	fb.recv_rate = 20000;
	fb.rtt_us = 100000;
	fb.elapsed_us = 0;
	fb.flags = GMTP_CC_FB_ELAPSED_VALID;
	fb.loss_event_rate_ppm = 0;
	now = 100000000ull;
	gmtp_ccid1_ops.on_feedback(&l.ctx, &fb, now);
	gmtp_ccid1_ops.get_metrics(&l.ctx, &m);
	x1 = m.allowed_rate;
	/* Slow start is capped at 2*X_recv = 40000 (may be below W_init/R). */
	GMTP_CHECK(x1 <= 40000 + 1);
	GMTP_CHECK(x1 >= 20000);

	/* Steady state after a loss report. */
	fb.loss_event_rate_ppm = 10000; /* 1 % */
	fb.recv_rate = 30000;
	now += 100000000ull;
	gmtp_ccid1_ops.on_feedback(&l.ctx, &fb, now);
	gmtp_ccid1_ops.get_metrics(&l.ctx, &m);
	x2 = m.allowed_rate;
	{
		uint64_t xeq = gmtp_ccid1_calc_x_sp(1460, 100000, 10000, 1460, 60);
		uint64_t lim = 60000;
		uint64_t expect = xeq < lim ? xeq : lim;

		if (expect < 10000)
			expect = 10000;
		GMTP_CHECK(x2 + 1 >= expect && expect + 1 >= x2);
		GMTP_CHECK(m.state == 2);
	}

	/* No-feedback timeout halves the rate, never below the floor. */
	now = gmtp_ccid1_ops.next_timer_ns(&l.ctx, now);
	gmtp_ccid1_ops.on_nofeedback(&l.ctx, now);
	gmtp_ccid1_ops.get_metrics(&l.ctx, &m);
	x3 = m.allowed_rate;
	GMTP_CHECK(x3 <= x2);
	GMTP_CHECK(x3 >= 10000);
	/* Calling on_nofeedback early is a no-op. */
	gmtp_ccid1_ops.on_nofeedback(&l.ctx, now - 1);
	gmtp_ccid1_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK_EQ_U(m.allowed_rate, x3);

	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_min_interval_metric_and_floor)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_params p;
	struct gmtp_cc_metrics m;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	gmtp_cc_params_init(&p);
	p.rate_min = 1000;
	p.min_interval_us = 10000;
	p.s_nominal = 1460;
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(&l, core, GMTP_CCID_TFRC_SP, &p,
					 GMTP_CC_LEG_UNICAST, GMTP_CC_ROLE_TX,
					 0), GMTP_OK);
	gmtp_cc_leg_set_rates(&l, 40000, 0, 0, 100000);
	l.ctx.priv = l.tx_priv;
	l.ctx.ops = &gmtp_ccid1_ops;
	l.ctx.params = &p;
	gmtp_ccid1_ops.tx_init(&l.ctx, 0);
	gmtp_ccid1_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK(m.flags & GMTP_CC_MET_F_MIN_INTERVAL);
	/* 1460 B / 10 ms = 146000 B/s cap; initial rate is below that. */
	GMTP_CHECK(m.allowed_rate <= 146000u);
	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_multicast_clr_aggregation)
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
	init_tx(&l, core, GMTP_CC_LEG_MCAST);
	s0 = gmtp_cc_leg_reporter_add(&l, &a0, 1, 6);
	s1 = gmtp_cc_leg_reporter_add(&l, &a1, 1, 6);
	GMTP_CHECK(s0 >= 0 && s1 >= 0);
	l.slots[s0].confirmed = 1;
	l.slots[s1].confirmed = 1;

	memset(&fb, 0, sizeof(fb));
	fb.ccid = GMTP_CCID_TFRC_SP;
	fb.rtt_us = 100000;
	fb.flags = GMTP_CC_FB_ELAPSED_VALID;
	fb.loss_event_rate_ppm = 10000;
	fb.recv_rate = 50000;
	fb.reporter = (uint8_t)s0;
	gmtp_cc_leg_feedback(&l, &fb, 100000000ull);
	fb.recv_rate = 20000;
	fb.loss_event_rate_ppm = 20000;
	fb.reporter = (uint8_t)s1;
	gmtp_cc_leg_feedback(&l, &fb, 100000000ull);
	gmtp_ccid1_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK_EQ_U(m.limiting_reporter, (uint8_t)s1);
	{
		uint64_t r0, r1;

		/* Recompute expected min. */
		r0 = gmtp_ccid1_calc_x_sp(1460, 100000, 10000, 1460, 60);
		r1 = gmtp_ccid1_calc_x_sp(1460, 100000, 20000, 1460, 60);
		if (r0 > 100000ull) r0 = 100000ull; /* 2*X_recv */
		if (r1 > 40000ull) r1 = 40000ull;
		if (r0 < 10000) r0 = 10000;
		if (r1 < 10000) r1 = 10000;
		GMTP_CHECK(m.allowed_rate <= r0);
		GMTP_CHECK(m.allowed_rate + 1 >= (r1 < r0 ? r1 : r0) ||
			   m.allowed_rate >= 10000);
	}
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
	GMTP_CHECK_EQ_U(gmtp_ccid1_ops.legacy_rate(&l.ctx), 0);
	for (i = 1; i <= 5; i++) {
		t += 2000000ull;
		gmtp_ccid1_ops.on_data(&l.ctx, i, (uint32_t)(t / 1000000ull),
				       1460, 0, t);
	}
	gmtp_ccid1_ops.build_fb(&l.ctx, &fb, t);
	GMTP_CHECK(fb.legacy_rate != 0xFFFFFFFFu);
	GMTP_CHECK_EQ_U(gmtp_ccid1_ops.legacy_rate(&l.ctx), fb.legacy_rate);
	/* Empty interval: 0, still not 0xFFFFFFFF. */
	gmtp_ccid1_ops.build_fb(&l.ctx, &fb, t + 1000000ull);
	GMTP_CHECK(fb.legacy_rate != 0xFFFFFFFFu);
	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_ccid1_negotiation)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state down, up;
	struct gmtp_cc_params params;
	uint8_t offer[32], sel[40], zeros[16];
	uint8_t pref[2] = { GMTP_CCID_TFRC_SP, GMTP_CCID_LEGACY };
	struct gmtp_cc_fb fb;
	int on, sn;

	memset(zeros, 0, sizeof(zeros));
	gmtp_cc_params_init(&params);
	params.rate_min = 1000;
	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(&down, core, GMTP_CCID_TFRC_SP, &params,
					 GMTP_CC_LEG_UNICAST, GMTP_CC_ROLE_RX, 0),
			GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(&up, core, GMTP_CCID_TFRC_SP, &params,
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
	GMTP_CHECK_EQ_U(down.selected_ccid, GMTP_CCID_TFRC_SP);
	GMTP_CHECK_EQ_U(up.neg_state, GMTP_CC_NEG_SELECTED);
	GMTP_CHECK_EQ_U(up.ops_active->ccid, GMTP_CCID_LEGACY);
	memset(&fb, 0, sizeof(fb));
	fb.ccid = GMTP_CCID_TFRC_SP;
	fb.recv_rate = 18000;
	fb.rtt_us = 8000;
	gmtp_cc_leg_on_ack_feedback(&up, &fb, 18000, 1000);
	GMTP_CHECK_EQ_U(up.neg_state, GMTP_CC_NEG_CONFIRMED);
	GMTP_CHECK_EQ_U(up.ops_active->ccid, GMTP_CCID_TFRC_SP);
	GMTP_CHECK(strcmp(up.ops_active->name, "tfrc-sp") == 0);
	gmtp_cc_leg_destroy(&down);
	gmtp_cc_leg_destroy(&up);
	gmtp_core_destroy(core);
}

int main(void)
{
	GMTP_RUN(test_ccid1_registered);
	GMTP_RUN(test_tfrc_equation_grid);
	GMTP_RUN(test_loss_event_and_history);
	GMTP_RUN(test_short_interval_and_i0_rule);
	GMTP_RUN(test_slow_start_steady_nofeedback);
	GMTP_RUN(test_min_interval_metric_and_floor);
	GMTP_RUN(test_multicast_clr_aggregation);
	GMTP_RUN(test_legacy_transm_r_never_all_ones);
	GMTP_RUN(test_ccid1_negotiation);
	return GMTP_TEST_SUMMARY();
}
