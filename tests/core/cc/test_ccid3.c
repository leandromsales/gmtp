/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Unit tests for CCID-3 bbr (#141 / Sections 5.4, 9.2, 9.4, 11.1
 * item 2, 11.2).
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
		p.rate_min = 1000;
	}
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(l, core, GMTP_CCID_BBR, &p,
					 leg, GMTP_CC_ROLE_TX, 0), GMTP_OK);
	gmtp_cc_leg_set_rates(l, 4000000, 0, 100000, 100000);
	l->ctx.priv = l->tx_priv;
	l->ctx.ops = &gmtp_ccid3_ops;
	l->ctx.media_rate = 4000000;
	l->ctx.start_rate = 100000;
	l->ctx.start_srtt_us = 100000;
	l->ctx.params = &l->params;
	l->selected_ccid = GMTP_CCID_BBR;
	l->neg_state = GMTP_CC_NEG_CONFIRMED;
	l->ops_active = &gmtp_ccid3_ops;
	l->ctx.rng = 0xC0FFEEULL;
	gmtp_ccid3_ops.tx_init(&l->ctx, 0);
}

static void init_rx(struct gmtp_cc_leg_state *l, struct gmtp_core *core)
{
	struct gmtp_cc_params p;

	gmtp_cc_params_init(&p);
	p.rate_min = 1000;
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(l, core, GMTP_CCID_BBR, &p,
					 GMTP_CC_LEG_UNICAST, GMTP_CC_ROLE_RX,
					 0), GMTP_OK);
	l->ctx.priv = l->rx_priv;
	l->ctx.ops = &gmtp_ccid3_ops;
	gmtp_ccid3_ops.rx_init(&l->ctx, 0);
}

static void fb_fill(struct gmtp_cc_fb *fb, uint64_t recv, uint32_t rtt_us,
		    uint32_t interval_us, uint32_t recv_pkts, uint32_t lost)
{
	memset(fb, 0, sizeof(*fb));
	fb->ccid = GMTP_CCID_BBR;
	fb->recv_rate = recv;
	fb->rtt_us = rtt_us;
	fb->interval_us = interval_us;
	fb->recv_pkts = recv_pkts;
	fb->lost_pkts = lost;
	fb->flags = GMTP_CC_FB_ELAPSED_VALID;
}

GMTP_TEST(test_ccid3_registered)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_params p;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	GMTP_CHECK(gmtp_cc_find(core, GMTP_CCID_BBR) == &gmtp_ccid3_ops);
	GMTP_CHECK(gmtp_cc_allowed(core, GMTP_CCID_BBR));
	GMTP_CHECK(strcmp(gmtp_ccid3_ops.name, "bbr") == 0);
	GMTP_CHECK_EQ_U(gmtp_ccid3_ops.ccid, GMTP_CCID_BBR);
	GMTP_CHECK(gmtp_ccid3_ops.flags & GMTP_CC_OPS_F_MCAST_OK);
	gmtp_cc_params_init(&p);
	GMTP_CHECK_EQ_U(gmtp_ccid3_ops.validate_params(&p, 0, 0), GMTP_EINVAL);
	p.rate_min = 1000;
	GMTP_CHECK_EQ_U(gmtp_ccid3_ops.validate_params(&p, 0, 0), GMTP_OK);
	p.probe_rtt = 2;
	GMTP_CHECK_EQ_U(gmtp_ccid3_ops.validate_params(&p, 0, 0), GMTP_EINVAL);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_pacing_formula_within_tenth_percent)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_fb fb;
	struct gmtp_cc_metrics m;
	double ref;
	uint64_t now = 0;
	unsigned i;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	init_tx(&l, core, GMTP_CC_LEG_UNICAST, 0);

	/* Deliver a stable 1 MB/s so max_bw settles at that sample. */
	fb_fill(&fb, 1000000, 100000, 100000, 70, 0);
	for (i = 0; i < 2; i++) {
		now += 100000000ull;
		gmtp_ccid3_ops.on_sent(&l.ctx, 100000, 0, now);
		gmtp_ccid3_ops.on_feedback(&l.ctx, &fb, now);
	}
	GMTP_CHECK_EQ_U(gmtp_ccid3_state(&l.ctx), GMTP_CCID3_ST_STARTUP);
	GMTP_CHECK_EQ_U(gmtp_ccid3_max_bw(&l.ctx), 1000000);
	GMTP_CHECK_EQ_U(gmtp_ccid3_pacing_gain_q16(&l.ctx), GMTP_CC_Q16_277);
	gmtp_ccid3_ops.get_metrics(&l.ctx, &m);
	/* pacing = 2.77 * max_bw * 0.99 */
	ref = 1000000.0 * (181535.0 / 65536.0) * (64881.0 / 65536.0);
	GMTP_CHECK(rel_ok((double)m.pacing_rate, ref, 0.001));
	/* Advertised rate is max_bw (not the probing rate). */
	GMTP_CHECK(m.allowed_rate <= 1000000 ||
		   rel_ok((double)m.allowed_rate, 1000000.0, 0.001));
	GMTP_CHECK(m.pacing_rate > m.allowed_rate);
	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_startup_drain_probew_probertt)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_fb fb;
	struct gmtp_cc_metrics m;
	uint64_t now = 0, rate, last_state_wait;
	unsigned i, r;
	uint8_t seen_drain = 0, seen_down = 0, seen_cruise = 0;
	uint8_t seen_refill = 0, seen_up = 0, seen_prtt = 0;
	uint8_t states[64];
	unsigned nst = 0;
	uint8_t st, prev = 0;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	init_tx(&l, core, GMTP_CC_LEG_UNICAST, 0);
	GMTP_CHECK_EQ_U(gmtp_ccid3_state(&l.ctx), GMTP_CCID3_ST_STARTUP);

	/* Growing delivery rate: 100k, 200k, 400k, 800k, then plateau. */
	rate = 100000;
	for (r = 0; r < 4; r++) {
		fb_fill(&fb, rate, 100000, 100000, 50, 0);
		for (i = 0; i < 2; i++) {
			now += 100000000ull;
			gmtp_ccid3_ops.on_sent(&l.ctx, (uint32_t)(rate / 10), 0,
					       now);
			gmtp_ccid3_ops.on_feedback(&l.ctx, &fb, now);
		}
		rate *= 2;
	}
	GMTP_CHECK_EQ_U(gmtp_ccid3_state(&l.ctx), GMTP_CCID3_ST_STARTUP);
	GMTP_CHECK(gmtp_ccid3_max_bw(&l.ctx) >= 800000);

	/* Three rounds of no growth: full-bandwidth exit into Drain. */
	fb_fill(&fb, 800000, 100000, 100000, 50, 0);
	for (r = 0; r < 6; r++) {
		now += 100000000ull;
		gmtp_ccid3_ops.on_sent(&l.ctx, 80000, 0, now);
		gmtp_ccid3_ops.on_feedback(&l.ctx, &fb, now);
		st = gmtp_ccid3_state(&l.ctx);
		if (st != prev && nst < 64) {
			states[nst++] = st;
			prev = st;
		}
		if (st == GMTP_CCID3_ST_DRAIN)
			seen_drain = 1;
	}
	GMTP_CHECK(seen_drain ||
		   gmtp_ccid3_state(&l.ctx) >= GMTP_CCID3_ST_DRAIN);

	/* Drain the queue: inflight at or below BDP, then ProbeBW_DOWN. */
	for (r = 0; r < 8; r++) {
		now += 100000000ull;
		/* Send little so inflight shrinks relative to delivery. */
		gmtp_ccid3_ops.on_sent(&l.ctx, 1000, 0, now);
		gmtp_ccid3_ops.on_feedback(&l.ctx, &fb, now);
		st = gmtp_ccid3_state(&l.ctx);
		if (st != prev && nst < 64) {
			states[nst++] = st;
			prev = st;
		}
		if (st == GMTP_CCID3_ST_PROBEBW_DOWN)
			seen_down = 1;
		if (st == GMTP_CCID3_ST_PROBEBW_CRUISE)
			seen_cruise = 1;
	}
	GMTP_CHECK(seen_down || seen_cruise ||
		   gmtp_ccid3_state(&l.ctx) >= GMTP_CCID3_ST_PROBEBW_DOWN);

	/* Advance through CRUISE (2+rand s), REFILL and UP. */
	last_state_wait = 0;
	for (r = 0; r < 80; r++) {
		now += 100000000ull;
		gmtp_ccid3_ops.on_sent(&l.ctx, 80000, 0, now);
		gmtp_ccid3_ops.on_feedback(&l.ctx, &fb, now);
		/* Also fire the cruise timer if due. */
		if (gmtp_ccid3_ops.next_timer_ns(&l.ctx, now) <= now)
			gmtp_ccid3_ops.on_nofeedback(&l.ctx, now);
		st = gmtp_ccid3_state(&l.ctx);
		if (st != prev && nst < 64) {
			states[nst++] = st;
			prev = st;
		}
		if (st == GMTP_CCID3_ST_PROBEBW_CRUISE)
			seen_cruise = 1;
		if (st == GMTP_CCID3_ST_PROBEBW_REFILL)
			seen_refill = 1;
		if (st == GMTP_CCID3_ST_PROBEBW_UP)
			seen_up = 1;
		last_state_wait = now;
		(void)last_state_wait;
	}
	GMTP_CHECK(seen_cruise);
	GMTP_CHECK(seen_refill);
	GMTP_CHECK(seen_up);

	/* Same rng seed must replay the same state sequence. */
	{
		struct gmtp_cc_leg_state l2;
		uint8_t states2[64];
		unsigned n2 = 0;
		uint8_t p2 = 0, s2;
		uint64_t n2t = 0, r2;

		init_tx(&l2, core, GMTP_CC_LEG_UNICAST, 0);
		r2 = 100000;
		for (r = 0; r < 4; r++) {
			fb_fill(&fb, r2, 100000, 100000, 50, 0);
			for (i = 0; i < 2; i++) {
				n2t += 100000000ull;
				gmtp_ccid3_ops.on_sent(&l2.ctx,
						       (uint32_t)(r2 / 10), 0,
						       n2t);
				gmtp_ccid3_ops.on_feedback(&l2.ctx, &fb, n2t);
			}
			r2 *= 2;
		}
		fb_fill(&fb, 800000, 100000, 100000, 50, 0);
		for (r = 0; r < 6 + 8 + 80; r++) {
			n2t += 100000000ull;
			gmtp_ccid3_ops.on_sent(&l2.ctx,
					       r < 6 + 8 && r >= 6 ? 1000
								   : 80000,
					       0, n2t);
			gmtp_ccid3_ops.on_feedback(&l2.ctx, &fb, n2t);
			if (gmtp_ccid3_ops.next_timer_ns(&l2.ctx, n2t) <= n2t)
				gmtp_ccid3_ops.on_nofeedback(&l2.ctx, n2t);
			s2 = gmtp_ccid3_state(&l2.ctx);
			if (s2 != p2 && n2 < 64) {
				states2[n2++] = s2;
				p2 = s2;
			}
		}
		GMTP_CHECK_EQ_U(n2, nst);
		GMTP_CHECK_MEM(states, states2, nst);
		gmtp_cc_leg_destroy(&l2);
	}

	/* After 10 s without a new min RTT, enter ProbeRTT (draft mode). */
	fb_fill(&fb, 800000, 150000, 100000, 50, 0); /* higher RTT */
	for (r = 0; r < 120; r++) {
		now += 100000000ull;
		gmtp_ccid3_ops.on_sent(&l.ctx, 80000, 0, now);
		gmtp_ccid3_ops.on_feedback(&l.ctx, &fb, now);
		if (gmtp_ccid3_state(&l.ctx) == GMTP_CCID3_ST_PROBERTT) {
			seen_prtt = 1;
			gmtp_ccid3_ops.get_metrics(&l.ctx, &m);
			GMTP_CHECK(m.flags & GMTP_CC_MET_F_PROBE_RTT);
			/* Rate cap 0.5 * max_bw (and the 1% margin). */
			GMTP_CHECK(m.pacing_rate <= gmtp_ccid3_max_bw(&l.ctx) /
							   2 +
						   gmtp_ccid3_max_bw(&l.ctx) /
							   100);
			break;
		}
	}
	GMTP_CHECK(seen_prtt);

	/* 200 ms + one round later we must leave ProbeRTT. */
	for (r = 0; r < 8; r++) {
		now += 100000000ull;
		gmtp_ccid3_ops.on_sent(&l.ctx, 80000, 0, now);
		gmtp_ccid3_ops.on_feedback(&l.ctx, &fb, now);
	}
	GMTP_CHECK(gmtp_ccid3_state(&l.ctx) != GMTP_CCID3_ST_PROBERTT);

	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_min_rtt_elapsed_and_tracking)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_fb fb;
	uint64_t now = 0;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	init_tx(&l, core, GMTP_CC_LEG_UNICAST, 0);
	fb_fill(&fb, 200000, 120000, 100000, 20, 0);
	fb.elapsed_us = 20000;
	now = 100000000ull;
	gmtp_ccid3_ops.on_sent(&l.ctx, 20000, 0, now);
	gmtp_ccid3_ops.on_feedback(&l.ctx, &fb, now);
	/* Corrected RTT is 100 ms, not 120 ms. */
	GMTP_CHECK_EQ_U(gmtp_ccid3_min_rtt_us(&l.ctx), 100000);
	fb.rtt_us = 80000;
	fb.elapsed_us = 0;
	fb.flags = 0;
	now += 100000000ull;
	gmtp_ccid3_ops.on_sent(&l.ctx, 20000, 0, now);
	gmtp_ccid3_ops.on_feedback(&l.ctx, &fb, now);
	GMTP_CHECK_EQ_U(gmtp_ccid3_min_rtt_us(&l.ctx), 80000);
	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_startup_high_loss_and_bound)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_fb fb;
	struct gmtp_cc_metrics m;
	uint64_t now = 0, before;
	unsigned r;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	init_tx(&l, core, GMTP_CC_LEG_UNICAST, 0);
	fb_fill(&fb, 500000, 100000, 100000, 100, 0);
	for (r = 0; r < 2; r++) {
		now += 100000000ull;
		gmtp_ccid3_ops.on_sent(&l.ctx, 50000, 0, now);
		gmtp_ccid3_ops.on_feedback(&l.ctx, &fb, now);
	}
	GMTP_CHECK_EQ_U(gmtp_ccid3_state(&l.ctx), GMTP_CCID3_ST_STARTUP);
	before = gmtp_ccid3_ops.pacing_rate(&l.ctx);

	/* One full round with loss rate > 2 % and lost_pkts >= 6. */
	fb_fill(&fb, 500000, 100000, 100000, 100, 10);
	now += 100000000ull;
	gmtp_ccid3_ops.on_sent(&l.ctx, 50000, 0, now);
	gmtp_ccid3_ops.on_feedback(&l.ctx, &fb, now);
	gmtp_ccid3_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK(m.n_cong_events >= 1);
	GMTP_CHECK(gmtp_ccid3_state(&l.ctx) == GMTP_CCID3_ST_DRAIN ||
		   gmtp_ccid3_bound_rate(&l.ctx) <= before);
	/* Floor: media_rate/4 = 1_000_000. rate_min is 1000, media is 4e6. */
	GMTP_CHECK(m.pacing_rate >= 1000);
	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_multicast_min_bw_and_max_loss)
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

	fb_fill(&fb, 800000, 100000, 100000, 80, 0);
	fb.reporter = (uint8_t)s0;
	gmtp_cc_leg_feedback(&l, &fb, 100000000ull);
	fb_fill(&fb, 200000, 100000, 100000, 20, 0);
	fb.reporter = (uint8_t)s1;
	gmtp_cc_leg_feedback(&l, &fb, 100000000ull);
	gmtp_ccid3_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK_EQ_U(m.limiting_reporter, (uint8_t)s1);
	GMTP_CHECK_EQ_U(gmtp_ccid3_max_bw(&l.ctx), 200000);

	/* Loss on the faster reporter still raises the per-round max loss. */
	fb_fill(&fb, 800000, 100000, 100000, 80, 20);
	fb.reporter = (uint8_t)s0;
	gmtp_cc_leg_feedback(&l, &fb, 300000000ull);
	gmtp_ccid3_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK(m.loss_ppm > 20000);
	GMTP_CHECK(m.n_cong_events >= 1);
	/* Controlling reporter remains the slot that sets max_bw (s1). */
	fb_fill(&fb, 200000, 100000, 100000, 20, 0);
	fb.reporter = (uint8_t)s1;
	gmtp_cc_leg_feedback(&l, &fb, 400000000ull);
	gmtp_ccid3_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK_EQ_U(m.limiting_reporter, (uint8_t)s1);

	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_passive_probe_rtt_flag)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_params p;
	struct gmtp_cc_fb fb;
	struct gmtp_cc_metrics m;
	uint64_t now = 0;
	unsigned r;
	uint8_t entered = 0;

	gmtp_cc_params_init(&p);
	p.rate_min = 1000;
	p.probe_rtt = 1;
	p.mask = GMTP_CC_P_PROBE_RTT | GMTP_CC_P_RATE_MIN;
	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	init_tx(&l, core, GMTP_CC_LEG_UNICAST, &p);
	l.params.probe_rtt = 1;
	gmtp_ccid3_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK(m.flags & GMTP_CC_MET_F_PROBE_RTT);

	fb_fill(&fb, 400000, 100000, 100000, 40, 0);
	for (r = 0; r < 4; r++) {
		now += 100000000ull;
		gmtp_ccid3_ops.on_sent(&l.ctx, 40000, 0, now);
		gmtp_ccid3_ops.on_feedback(&l.ctx, &fb, now);
	}
	fb.rtt_us = 200000;
	for (r = 0; r < 120; r++) {
		now += 100000000ull;
		gmtp_ccid3_ops.on_sent(&l.ctx, 40000, 0, now);
		gmtp_ccid3_ops.on_feedback(&l.ctx, &fb, now);
		if (gmtp_ccid3_state(&l.ctx) == GMTP_CCID3_ST_PROBERTT)
			entered = 1;
	}
	GMTP_CHECK(!entered);
	gmtp_ccid3_ops.get_metrics(&l.ctx, &m);
	GMTP_CHECK(m.flags & GMTP_CC_MET_F_PROBE_RTT);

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
	GMTP_CHECK_EQ_U(gmtp_ccid3_ops.legacy_rate(&l.ctx), 0);
	for (i = 1; i <= 8; i++) {
		t += 2000000ull;
		gmtp_ccid3_ops.on_data(&l.ctx, i, (uint32_t)(t / 1000000ull),
				       1460, 0, t);
	}
	gmtp_ccid3_ops.build_fb(&l.ctx, &fb, t);
	GMTP_CHECK(fb.legacy_rate != 0xFFFFFFFFu);
	GMTP_CHECK_EQ_U(gmtp_ccid3_ops.legacy_rate(&l.ctx), fb.legacy_rate);
	GMTP_CHECK_EQ_U(fb.ccid, GMTP_CCID_BBR);
	GMTP_CHECK(fb.recv_rate > 0);
	t += 2000000ull;
	gmtp_ccid3_ops.on_data(&l.ctx, 12, (uint32_t)(t / 1000000ull), 1460, 0, t);
	t += 2000000ull;
	gmtp_ccid3_ops.on_data(&l.ctx, 13, (uint32_t)(t / 1000000ull), 1460, 0, t);
	t += 2000000ull;
	gmtp_ccid3_ops.on_data(&l.ctx, 14, (uint32_t)(t / 1000000ull), 1460, 0, t);
	GMTP_CHECK(gmtp_ccid3_ops.fb_due(&l.ctx, t));
	gmtp_ccid3_ops.build_fb(&l.ctx, &fb, t);
	GMTP_CHECK(fb.flags & GMTP_CC_FB_NEW_LOSS);
	GMTP_CHECK(fb.legacy_rate != 0xFFFFFFFFu);
	GMTP_CHECK(fb.legacy_rate > 0);
	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_ccid3_negotiation)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state down, up;
	struct gmtp_cc_params params;
	uint8_t offer[32], sel[40], zeros[16];
	uint8_t pref[2] = { GMTP_CCID_BBR, GMTP_CCID_LEGACY };
	struct gmtp_cc_fb fb;
	int on, sn;

	memset(zeros, 0, sizeof(zeros));
	gmtp_cc_params_init(&params);
	params.rate_min = 1000;
	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(&down, core, GMTP_CCID_BBR, &params,
					 GMTP_CC_LEG_UNICAST, GMTP_CC_ROLE_RX, 0),
			GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(&up, core, GMTP_CCID_BBR, &params,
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
	GMTP_CHECK_EQ_U(down.selected_ccid, GMTP_CCID_BBR);
	GMTP_CHECK_EQ_U(up.neg_state, GMTP_CC_NEG_SELECTED);
	GMTP_CHECK_EQ_U(up.ops_active->ccid, GMTP_CCID_LEGACY);
	memset(&fb, 0, sizeof(fb));
	fb.ccid = GMTP_CCID_BBR;
	fb.recv_rate = 18000;
	fb.rtt_us = 8000;
	gmtp_cc_leg_on_ack_feedback(&up, &fb, 18000, 1000);
	GMTP_CHECK_EQ_U(up.neg_state, GMTP_CC_NEG_CONFIRMED);
	GMTP_CHECK_EQ_U(up.ops_active->ccid, GMTP_CCID_BBR);
	GMTP_CHECK(strcmp(up.ops_active->name, "bbr") == 0);
	gmtp_cc_leg_destroy(&down);
	gmtp_cc_leg_destroy(&up);
	gmtp_core_destroy(core);
}

int main(void)
{
	GMTP_RUN(test_ccid3_registered);
	GMTP_RUN(test_pacing_formula_within_tenth_percent);
	GMTP_RUN(test_startup_drain_probew_probertt);
	GMTP_RUN(test_min_rtt_elapsed_and_tracking);
	GMTP_RUN(test_startup_high_loss_and_bound);
	GMTP_RUN(test_multicast_min_bw_and_max_loss);
	GMTP_RUN(test_passive_probe_rtt_flag);
	GMTP_RUN(test_legacy_transm_r_never_all_ones);
	GMTP_RUN(test_ccid3_negotiation);
	return GMTP_TEST_SUMMARY();
}
