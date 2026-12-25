/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Unit tests for the CCID framework (#138 / Section 11.1 items 1, 3-7, 9).
 */
#include "gmtp_test.h"
#include "gmtp_hal_mock.h"
#include "gmtp/core.h"
#include "gmtp/cc.h"
#include "gmtp/wire.h"
#include "gmtp_udp.h"
#include "gmtp/addr.h"
#include <stddef.h>

#include <string.h>

/* ---------- 11.1 item 1: math helpers ---------- */

GMTP_TEST(test_isqrt64)
{
	unsigned k;
	uint64_t x;

	GMTP_CHECK_EQ_U(gmtp_cc_isqrt64(0), 0);
	GMTP_CHECK_EQ_U(gmtp_cc_isqrt64(1), 1);
	GMTP_CHECK_EQ_U(gmtp_cc_isqrt64(2), 1);
	GMTP_CHECK_EQ_U(gmtp_cc_isqrt64(3), 1);
	GMTP_CHECK_EQ_U(gmtp_cc_isqrt64(4), 2);
	GMTP_CHECK_EQ_U(gmtp_cc_isqrt64(UINT64_MAX), 0xFFFFFFFFu);
	for (k = 1; k < 32; k++) {
		uint64_t p = 1ull << k;
		uint32_t r = gmtp_cc_isqrt64(p);

		GMTP_CHECK((uint64_t)r * r <= p);
		GMTP_CHECK((r + 1ull) * (r + 1ull) > p);
		if ((k % 2u) == 0)
			GMTP_CHECK_EQ_U(r, 1u << (k / 2));
		if (p > 1) {
			uint32_t rm = gmtp_cc_isqrt64(p - 1);

			GMTP_CHECK(rm * (uint64_t)rm <= p - 1);
			GMTP_CHECK((rm + 1ull) * (rm + 1ull) > p - 1);
		}
	}
	for (x = 1; x < 10000; x++) {
		uint32_t r = gmtp_cc_isqrt64(x);

		GMTP_CHECK((uint64_t)r * r <= x);
		GMTP_CHECK((r + 1ull) * (r + 1ull) > x);
	}
}

GMTP_TEST(test_icbrt64)
{
	uint32_t n;
	uint64_t cub;

	GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(0), 0);
	GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(1), 1);
	GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(8), 2);
	GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(27), 3);
	GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(26), 2);
	GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(28), 3);
	for (n = 0; n < 2000; n++) {
		cub = (uint64_t)n * n * n;
		GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(cub), n);
		if (n && cub > 0)
			GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(cub - 1), n - 1);
		if (n && cub < UINT64_MAX)
			GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(cub + 1), n);
	}
	/* 2^k and 2^k-1 boundaries, plus UINT64_MAX (cbrt ~ 2^21.33). */
	GMTP_CHECK_EQ_U(gmtp_cc_icbrt64(UINT64_MAX), 2642245u);
	GMTP_CHECK(gmtp_cc_icbrt64(1ull << 63) >= (1u << 21));
	{
		uint32_t r = gmtp_cc_icbrt64(UINT64_MAX);
		uint64_t r2 = (uint64_t)r * r;
		uint64_t np1 = r + 1ull;

		GMTP_CHECK(r2 <= UINT64_MAX / r);
		GMTP_CHECK(r2 * r <= UINT64_MAX);
		GMTP_CHECK(np1 > UINT64_MAX / np1 || np1 * np1 > UINT64_MAX / np1);
	}
}

GMTP_TEST(test_mul_q16_muldiv)
{
	GMTP_CHECK_EQ_U(gmtp_cc_mul_q16(65536, 65536), 65536); /* 1*1 */
	GMTP_CHECK_EQ_U(gmtp_cc_mul_q16(1000, 32768), 500);    /* *0.5 */
	GMTP_CHECK_EQ_U(gmtp_cc_mul_q16(1ull << 62, 1), UINT64_MAX);
	GMTP_CHECK_EQ_U(gmtp_cc_div64(10, 0), UINT64_MAX);
	GMTP_CHECK_EQ_U(gmtp_cc_div64(10, 2), 5);
	GMTP_CHECK_EQ_U(gmtp_cc_muldiv64(100, 3, 2), 150);
	GMTP_CHECK_EQ_U(gmtp_cc_muldiv64(0xAAAAAAAAAAAAAAABULL, 3, 2),
			UINT64_MAX);
	GMTP_CHECK_EQ_U(gmtp_cc_muldiv64(UINT64_MAX, 2, 1), UINT64_MAX);
	GMTP_CHECK_EQ_U((uint64_t)gmtp_cc_smuldiv64(-100, 3, 2), (uint64_t)(int64_t)-150);
	GMTP_CHECK_EQ_U((uint64_t)gmtp_cc_smuldiv64(INT64_MIN, 2, 1),
			(uint64_t)INT64_MIN);
	GMTP_CHECK_EQ_U((uint64_t)gmtp_cc_smuldiv64(100, 3, 2), 150);
}

GMTP_TEST(test_exp_rand_minmax)
{
	struct gmtp_cc_ctx c;
	struct gmtp_cc_minmax m;
	static const uint32_t expect[8] = {
		0x47e4ce4b, 0xabcfa6a8, 0xb9d10d8f, 0x4db418a0,
		0x0e6199b0, 0xc8674bcb, 0xd052b2d8, 0xac718cf8
	};
	unsigned i;

	GMTP_CHECK_EQ_U(gmtp_cc_exp_neg_q16(0), 65536);
	GMTP_CHECK_EQ_U(gmtp_cc_exp_neg_q16(8u * 65536u), 0);
	GMTP_CHECK(gmtp_cc_exp_neg_q16(65536) < 65536); /* exp(-1) */
	gmtp_hal_memset(&c, 0, sizeof(c));
	c.rng = 1;
	for (i = 0; i < 8; i++)
		GMTP_CHECK_EQ_U(gmtp_cc_rand32(&c), expect[i]);
	c.rng = 1;
	GMTP_CHECK_EQ_U(gmtp_cc_rand32(&c), expect[0]); /* deterministic */
	gmtp_cc_minmax_reset(&m, 0, 10);
	GMTP_CHECK_EQ_U(gmtp_cc_minmax_running_min(&m, 100, 10, 7), 7);
	GMTP_CHECK_EQ_U(gmtp_cc_minmax_running_min(&m, 100, 200, 9), 9); /* window expired */
	gmtp_cc_minmax_reset(&m, 0, 1);
	GMTP_CHECK_EQ_U(gmtp_cc_minmax_running_max(&m, 100, 10, 5), 5);
	GMTP_CHECK_EQ_U(gmtp_cc_minmax_get(&m), 5);
}

/* ---------- 11.1 item 3: wire elements and examples ---------- */

GMTP_TEST(test_wire_examples)
{
	struct gmtp_cc_offer o;
	struct gmtp_cc_select s;
	uint8_t buf[64];
	int n;
	static const uint8_t offer_ex[] = {
		0x01, 0x0A, 0x01, 0x02, 0x0A, 0x0B, 0x0C, 0x0D, 0x04, 0x01
	};
	uint8_t sel_ex[26];
	uint8_t rid[16];
	unsigned i;

	memset(&o, 0, sizeof(o));
	o.flags = GMTP_CC_OFFER_F_ECN;
	o.n = 2;
	o.nonce = 0x0A0B0C0D;
	o.ccids[0] = 4;
	o.ccids[1] = 1;
	n = gmtp_cc_wire_build_offer(&o, buf, sizeof(buf));
	GMTP_CHECK_EQ_U(n, 10);
	GMTP_CHECK_MEM(buf, offer_ex, 10);
	memset(&o, 0, sizeof(o));
	GMTP_CHECK(gmtp_cc_wire_parse_offer(offer_ex, 10, &o) == 10);
	GMTP_CHECK_EQ_U(o.flags, 1);
	GMTP_CHECK_EQ_U(o.n, 2);
	GMTP_CHECK_EQ_U(o.nonce, 0x0A0B0C0D);
	GMTP_CHECK_EQ_U(o.ccids[0], 4);
	GMTP_CHECK_EQ_U(o.ccids[1], 1);

	/* Native CC packet with the same OFFER + two PAD (Section 8.4.1). */
	n = gmtp_cc_wire_build_cc_var(offer_ex, 10, buf, sizeof(buf));
	GMTP_CHECK_EQ_U(n, 16); /* 4 + 12 (10+2 pad) */
	GMTP_CHECK_EQ_U(buf[0], 1);
	GMTP_CHECK_EQ_U(buf[1], 0);
	GMTP_CHECK_EQ_U(buf[2], 0);
	GMTP_CHECK_EQ_U(buf[3], 12);
	GMTP_CHECK_MEM(buf + 4, offer_ex, 10);
	GMTP_CHECK_EQ_U(buf[14], 0);
	GMTP_CHECK_EQ_U(buf[15], 0);

	/* UDP option 0x85 */
	n = gmtp_cc_wire_build_udp_opt(offer_ex, 10, buf, sizeof(buf));
	GMTP_CHECK_EQ_U(n, 14);
	GMTP_CHECK_EQ_U(buf[0], 0x85);
	GMTP_CHECK_EQ_U(buf[1], 14);
	GMTP_CHECK_EQ_U(buf[2], 1);
	GMTP_CHECK_EQ_U(buf[3], 0);
	GMTP_CHECK_MEM(buf + 4, offer_ex, 10);

	memset(rid, 0, sizeof(rid));
	for (i = 0; i < 16; i++)
		rid[i] = (uint8_t)i;
	memset(&s, 0, sizeof(s));
	s.ccid = 4;
	s.flags = GMTP_CC_SEL_F_ECN;
	s.fb_interval_ms = 0;
	s.nonce = 0x0A0B0C0D;
	memcpy(s.selector_id, rid, 16);
	n = gmtp_cc_wire_build_select(&s, sel_ex, sizeof(sel_ex));
	GMTP_CHECK_EQ_U(n, 26);
	GMTP_CHECK_EQ_U(sel_ex[0], 2);
	GMTP_CHECK_EQ_U(sel_ex[1], 0x1A);
	GMTP_CHECK_EQ_U(sel_ex[2], 4);
	GMTP_CHECK_EQ_U(sel_ex[3], 1);
	GMTP_CHECK_MEM(sel_ex + 10, rid, 16);
}

GMTP_TEST(test_wire_malformed)
{
	struct gmtp_cc_offer o;
	uint8_t bad[64];
	const uint8_t *el;
	size_t elen;

	/* nonce 0 */
	memset(bad, 0, sizeof(bad));
	bad[0] = 1; bad[1] = 9; bad[3] = 1; bad[8] = 0;
	GMTP_CHECK(gmtp_cc_wire_parse_offer(bad, 9, &o) == GMTP_EINVAL);
	/* N = 0 */
	bad[1] = 8; bad[3] = 0; bad[4] = 1;
	GMTP_CHECK(gmtp_cc_wire_parse_offer(bad, 8, &o) == GMTP_EINVAL);
	/* unknown flag bits */
	bad[1] = 9; bad[2] = 0x04; bad[3] = 1; bad[4] = 1;
	GMTP_CHECK(gmtp_cc_wire_parse_offer(bad, 9, &o) == GMTP_EINVAL);
	/* duplicate CCIDs */
	bad[1] = 10; bad[2] = 0; bad[3] = 2; bad[4] = 1;
	bad[8] = 1; bad[9] = 1;
	GMTP_CHECK(gmtp_cc_wire_parse_offer(bad, 10, &o) == GMTP_EINVAL);
	/* short SELECT */
	bad[0] = 2; bad[1] = 10;
	GMTP_CHECK(gmtp_cc_wire_parse_select(bad, 10, 0) == GMTP_EINVAL);
	/* Len beyond container */
	bad[0] = 1; bad[1] = 20;
	GMTP_CHECK(gmtp_cc_wire_find(bad, 4, 1, &el, &elen) == GMTP_EINVAL);
	/* wrong ACK extension magic is ignored (returns 0) */
	bad[0] = 0x00; bad[1] = 8; bad[2] = 1; bad[3] = 0;
	GMTP_CHECK_EQ_U(gmtp_cc_wire_parse_ack_ext(bad, 8, &el, &elen), 0);
	/* FEEDBACK bit 7 set */
	memset(bad, 0, 48);
	bad[0] = 3; bad[1] = 48; bad[3] = 0x80;
	GMTP_CHECK(gmtp_cc_wire_parse_feedback(bad, 48, 0) == GMTP_EINVAL);
}

GMTP_TEST(test_udp_opt_unknown_and_type21)
{
	uint8_t inner[64], udp[128], opts[32];
	struct gmtp_udp_pkt pkt;
	enum gmtp_udp_rule r;
	struct gmtp_wire_pkt p;
	size_t ninner, nudp, nopt;

	/* A skip-bit option 0x86 (unknown) must be ignored (O2). */
	memset(&p, 0, sizeof(p));
	p.hdr.version = 1;
	p.hdr.type = GMTP_WIRE_REQUEST;
	p.hdr.hdrlen = (uint16_t)gmtp_wire_min_hdrlen(GMTP_WIRE_REQUEST);
	p.hdr.sport = 1;
	p.hdr.dport = 2;
	ninner = gmtp_wire_build(&p, inner, sizeof(inner));
	opts[0] = 0x86;
	opts[1] = 4;
	opts[2] = 0;
	opts[3] = 0;
	nopt = gmtp_udp_opt_pad(opts, 4, sizeof(opts));
	nudp = gmtp_udp_build(0, GMTP_UDP_PROFILE_1, opts, nopt, inner, ninner,
			      udp, sizeof(udp));
	GMTP_CHECK(nudp > 0);
	memset(&pkt, 0, sizeof(pkt));
	r = gmtp_udp_receive(udp, nudp, 0, &pkt);
	GMTP_CHECK_EQ_U(r, GMTP_UDP_OK);

	/* Type 21 over UDP is discarded (P3), even after the native
	 * sentinel moved to 22. */
	p.hdr.type = GMTP_WIRE_CC;
	p.v.cc.version = 1;
	p.v.cc.elem_len = 0;
	p.hdr.hdrlen = 40;
	ninner = gmtp_wire_build(&p, inner, sizeof(inner));
	nudp = gmtp_udp_build(0, GMTP_UDP_PROFILE_1, 0, 0, inner, ninner,
			      udp, sizeof(udp));
	r = gmtp_udp_receive(udp, nudp, 0, &pkt);
	GMTP_CHECK_EQ_U(r, GMTP_UDP_P3);
}

GMTP_TEST(test_native_cc_packet_and_ack_ext)
{
	struct gmtp_wire_pkt p;
	uint8_t buf[128], offer[16];
	struct gmtp_cc_offer o;
	int n, en;
	struct gmtp_cc_fb fb;
	uint8_t fb_el[48], ext[64];

	memset(&o, 0, sizeof(o));
	o.n = 1;
	o.nonce = 0x11111111;
	o.ccids[0] = 0;
	n = gmtp_cc_wire_build_offer(&o, offer, sizeof(offer));
	en = gmtp_cc_wire_build_cc_var(offer, (size_t)n, buf, sizeof(buf));
	memset(&p, 0, sizeof(p));
	p.hdr.version = 1;
	p.hdr.type = GMTP_WIRE_CC;
	p.v.cc.version = 1;
	p.v.cc.elem_len = (uint16_t)(en - 4);
	memcpy(p.ext, buf + 4, (size_t)(en - 4));
	p.ext_len = (size_t)(en - 4);
	p.hdr.hdrlen = (uint16_t)gmtp_wire_needed_hdrlen(&p);
	n = (int)gmtp_wire_build(&p, buf, sizeof(buf));
	GMTP_CHECK(n == (int)p.hdr.hdrlen);
	GMTP_CHECK_EQ_U((buf[0] >> 2) & 0x1f, GMTP_WIRE_CC);
	{
		struct gmtp_wire_pkt q;
		enum gmtp_wire_err e = gmtp_wire_parse(buf, (size_t)n, &q);

		GMTP_CHECK_EQ_U(e, GMTP_WIRE_OK);
		GMTP_CHECK_EQ_U(q.hdr.type, GMTP_WIRE_CC);
		GMTP_CHECK_EQ_U(q.v.cc.elem_len, p.v.cc.elem_len);
	}

	memset(&fb, 0, sizeof(fb));
	fb.ccid = 1;
	fb.recv_rate = 12345;
	fb.flags = GMTP_CC_FB_ELAPSED_VALID;
	GMTP_CHECK_EQ_U(gmtp_cc_wire_build_feedback(&fb, fb_el, sizeof(fb_el)), 48);
	en = gmtp_cc_wire_build_ack_ext(fb_el, 48, ext, sizeof(ext));
	GMTP_CHECK(en > 0);
	GMTP_CHECK_EQ_U(ext[0], 0xC7);
	{
		const uint8_t *elems;
		size_t elen;
		int pr = gmtp_cc_wire_parse_ack_ext(ext, (size_t)en, &elems, &elen);

		GMTP_CHECK(pr == en);
		GMTP_CHECK_EQ_U(elen, 48);
	}
}

/* ---------- 11.1 item 4: legacy safety ---------- */

GMTP_TEST(test_legacy_safety)
{
	struct gmtp_wire_pkt p;
	uint8_t buf[128];
	size_t n;
	unsigned types[] = {
		GMTP_WIRE_REQUEST, GMTP_WIRE_REQUESTNOTIFY, GMTP_WIRE_REGISTER,
		GMTP_WIRE_REGISTER_REPLY, GMTP_WIRE_ROUTE_NOTIFY
	};
	unsigned i;

	/* A compliant sender never puts CC data in those native packets:
	 * needed hdrlen equals the type minimum (plus relay list). */
	for (i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
		memset(&p, 0, sizeof(p));
		p.hdr.version = 1;
		p.hdr.type = (uint8_t)types[i];
		p.hdr.hdrlen = (uint16_t)gmtp_wire_needed_hdrlen(&p);
		GMTP_CHECK_EQ_U(p.hdr.hdrlen, gmtp_wire_min_hdrlen(types[i]));
		GMTP_CHECK_EQ_U(p.ext_len, 0);
	}

	/* A CC packet of type 21 is type < 22, so a model of legacy
	 * gmtp_check_packet() that tests type >= GMTP_PKT_INVALID (historical
	 * 21) would have discarded it; after the move, legacy nodes still
	 * compiled with INVALID=21 discard it, and capable nodes accept it.
	 * Model of historical check: type >= 21. */
	memset(&p, 0, sizeof(p));
	p.hdr.version = 1;
	p.hdr.type = GMTP_WIRE_CC;
	p.v.cc.version = 1;
	p.hdr.hdrlen = 40;
	n = gmtp_wire_build(&p, buf, sizeof(buf));
	GMTP_CHECK(n >= 40);
	{
		uint8_t type = (uint8_t)((buf[0] >> 2) & 0x1f);

		GMTP_CHECK(type >= 21); /* discarded by legacy check_packet */
		GMTP_CHECK_EQ_U(type, 21);
	}

	/* ACK with extension: a legacy reader still sees orig_tstamp. */
	memset(&p, 0, sizeof(p));
	p.hdr.version = 1;
	p.hdr.type = GMTP_WIRE_ACK;
	p.v.ack.orig_tstamp = 0xAABBCCDDu;
	p.ext[0] = 0xC7;
	p.ext[1] = 4;
	p.ext[2] = 1;
	p.ext[3] = 0;
	p.ext_len = 4;
	p.hdr.hdrlen = (uint16_t)gmtp_wire_needed_hdrlen(&p);
	n = gmtp_wire_build(&p, buf, sizeof(buf));
	{
		struct gmtp_wire_pkt q;

		GMTP_CHECK_EQ_U(gmtp_wire_parse(buf, n, &q), GMTP_WIRE_OK);
		GMTP_CHECK_EQ_U(q.v.ack.orig_tstamp, 0xAABBCCDDu);
		GMTP_CHECK(q.hdr.hdrlen > gmtp_wire_min_hdrlen(GMTP_WIRE_ACK));
	}
}

/* ---------- dummy CCID 128 for negotiation / aggregation ---------- */

struct dummy_priv {
	uint64_t rate;
	uint32_t nfb;
	uint8_t inited;
};

static int dummy_validate(const struct gmtp_cc_params *p,
			  uint64_t media_rate, uint64_t max_tx_rate)
{
	(void)max_tx_rate;
	if (p && p->rate_min == 0 && media_rate == 0)
		return GMTP_EINVAL;
	return GMTP_OK;
}

static void dummy_tx_init(struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	struct dummy_priv *s = (struct dummy_priv *)c->priv;

	(void)now_ns;
	s->rate = c->start_rate ? c->start_rate : 1000;
	s->inited = 1;
}

static void dummy_on_fb(struct gmtp_cc_ctx *c, const struct gmtp_cc_fb *fb,
			uint64_t now_ns)
{
	struct dummy_priv *s = (struct dummy_priv *)c->priv;

	(void)now_ns;
	s->nfb++;
	if (fb->recv_rate)
		s->rate = fb->recv_rate;
}

static void dummy_nofb(struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	(void)c;
	(void)now_ns;
}

static uint64_t dummy_rate(const struct gmtp_cc_ctx *c)
{
	return ((const struct dummy_priv *)c->priv)->rate;
}

static uint64_t dummy_timer(const struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	(void)c;
	return now_ns + 1000000000ull;
}

static void dummy_rx_init(struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	(void)now_ns;
	((struct dummy_priv *)c->priv)->inited = 1;
}

static void dummy_on_data(struct gmtp_cc_ctx *c, uint32_t seq, uint32_t ts,
			  uint32_t bytes, uint8_t ecn, uint64_t now_ns)
{
	(void)c; (void)seq; (void)ts; (void)bytes; (void)ecn; (void)now_ns;
}

static bool dummy_fb_due(const struct gmtp_cc_ctx *c, uint64_t now_ns)
{
	(void)c;
	(void)now_ns;
	return 1;
}

static void dummy_build_fb(struct gmtp_cc_ctx *c, struct gmtp_cc_fb *out,
			   uint64_t now_ns)
{
	(void)now_ns;
	memset(out, 0, sizeof(*out));
	out->ccid = c->ops->ccid;
	out->recv_rate = 50000;
	out->legacy_rate = 50000;
}

static uint32_t dummy_legacy(const struct gmtp_cc_ctx *c)
{
	(void)c;
	return 50000;
}

static void dummy_metrics(const struct gmtp_cc_ctx *c, struct gmtp_cc_metrics *m)
{
	memset(m, 0, sizeof(*m));
	m->ccid = c->ops->ccid;
	m->allowed_rate = dummy_rate(c);
}

static const struct gmtp_cc_ops dummy_ops = {
	.version = GMTP_CC_OPS_VERSION,
	.size = (uint16_t)sizeof(struct gmtp_cc_ops),
	.ccid = 128,
	.flags = GMTP_CC_OPS_F_MCAST_OK | GMTP_CC_OPS_F_EXPERIMENTAL,
	.name = "dummy",
	.tx_priv_size = (uint32_t)sizeof(struct dummy_priv),
	.rx_priv_size = (uint32_t)sizeof(struct dummy_priv),
	.validate_params = dummy_validate,
	.tx_init = dummy_tx_init,
	.on_feedback = dummy_on_fb,
	.on_nofeedback = dummy_nofb,
	.rep_rate = dummy_rate,
	.pacing_rate = dummy_rate,
	.next_timer_ns = dummy_timer,
	.rx_init = dummy_rx_init,
	.on_data = dummy_on_data,
	.fb_due = dummy_fb_due,
	.build_fb = dummy_build_fb,
	.legacy_rate = dummy_legacy,
	.get_metrics = dummy_metrics
};

/* ---------- 11.1 item 5: negotiation ---------- */

GMTP_TEST(test_registry_and_pref)
{
	struct gmtp_core *core = 0;
	uint8_t pref[8];
	uint8_t n;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	GMTP_CHECK(gmtp_cc_find(core, 0) == &gmtp_ccid0_ops);
	GMTP_CHECK(gmtp_cc_find(core, 1) == &gmtp_ccid1_ops);
	GMTP_CHECK(gmtp_cc_find(core, 2) == &gmtp_ccid2_ops);
	GMTP_CHECK(gmtp_cc_find(core, 3) == &gmtp_ccid3_ops);
	GMTP_CHECK(gmtp_cc_find(core, 4) == &gmtp_ccid4_ops);
	GMTP_CHECK(gmtp_cc_allowed(core, 0));
	GMTP_CHECK(gmtp_cc_allowed(core, 2));
	GMTP_CHECK(gmtp_cc_allowed(core, 3));
	GMTP_CHECK(gmtp_cc_allowed(core, 4));
	GMTP_CHECK_EQ_U(gmtp_cc_register(core, &dummy_ops), GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_cc_register(core, &dummy_ops), GMTP_EEXIST);
	GMTP_CHECK(gmtp_cc_find(core, 128) == &dummy_ops);
	{
		uint8_t allow[] = { 0, 128 };

		GMTP_CHECK_EQ_U(gmtp_cc_set_allowed(core, allow, 2), GMTP_OK);
		GMTP_CHECK(gmtp_cc_allowed(core, 128));
		GMTP_CHECK(gmtp_cc_allowed(core, 0));
	}
	n = 2;
	pref[0] = 128;
	pref[1] = 1;
	GMTP_CHECK_EQ_U(gmtp_cc_pref_prepare(pref, &n, 0), GMTP_OK);
	GMTP_CHECK_EQ_U(n, 3);
	GMTP_CHECK_EQ_U(pref[2], 0);
	n = 1;
	pref[0] = 128;
	GMTP_CHECK_EQ_U(gmtp_cc_pref_prepare(pref, &n, 1), GMTP_OK);
	GMTP_CHECK_EQ_U(n, 1);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_negotiation_unicast)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state down, up;
	struct gmtp_cc_params params;
	uint8_t offer[32], sel[40];
	int on, sn;
	uint8_t zeros[16];
	uint8_t pref[2] = { 128, 0 };
	struct gmtp_cc_fb fb;

	memset(zeros, 0, sizeof(zeros));
	gmtp_cc_params_init(&params);
	params.rate_min = 1000;
	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_cc_register(core, &dummy_ops), GMTP_OK);
	{
		uint8_t allow[] = { 0, 128 };

		gmtp_cc_set_allowed(core, allow, 2);
	}
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(&down, core, 128, &params,
					 GMTP_CC_LEG_UNICAST, GMTP_CC_ROLE_RX, 0),
			GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(&up, core, 128, &params,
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
	GMTP_CHECK_EQ_U(down.selected_ccid, 128);
	GMTP_CHECK_EQ_U(down.neg_state, GMTP_CC_NEG_CONFIRMED);
	GMTP_CHECK_EQ_U(down.ops_active->ccid, 128);
	GMTP_CHECK(gmtp_cc_leg_fb_due(&down, 1000));
	GMTP_CHECK_EQ_U(gmtp_cc_leg_build_fb(&down, &fb, 1000), GMTP_OK);
	GMTP_CHECK_EQ_U(fb.ccid, 128);
	GMTP_CHECK_EQ_U(up.neg_state, GMTP_CC_NEG_SELECTED);
	/* Upstream stays on CCID-0 until FEEDBACK element. */
	GMTP_CHECK_EQ_U(up.ops_active->ccid, 0);
	memset(&fb, 0, sizeof(fb));
	fb.ccid = 128;
	fb.recv_rate = 0; /* leave start_rate visible after hand-over */
	gmtp_cc_leg_on_ack_feedback(&up, &fb, 18000, 1000);
	GMTP_CHECK_EQ_U(up.neg_state, GMTP_CC_NEG_CONFIRMED);
	GMTP_CHECK_EQ_U(up.ops_active->ccid, 128);
	/* Hand-over seeded with start_rate (20000), not cold start 1000. */
	GMTP_CHECK_EQ_U(((struct dummy_priv *)up.ctx.priv)->rate, 20000);
	fb.recv_rate = 18000;
	gmtp_cc_leg_on_ack_feedback(&up, &fb, 18000, 2000);
	GMTP_CHECK_EQ_U(((struct dummy_priv *)up.ctx.priv)->rate, 18000);
	GMTP_CHECK_EQ_U(((struct dummy_priv *)up.ctx.priv)->nfb, 2);

	/* Nonce mismatch is ignored. */
	sel[6] ^= 0xFF;
	GMTP_CHECK(gmtp_cc_leg_on_select(&down, sel, (size_t)sn, zeros) < 0);
	sel[6] ^= 0xFF;

	/* Wrong selector id is ignored (native). */
	{
		uint8_t wrong[16];

		memset(wrong, 0x11, 16);
		GMTP_CHECK(gmtp_cc_leg_on_select(&down, sel, (size_t)sn, wrong) < 0);
	}

	gmtp_cc_leg_destroy(&down);
	gmtp_cc_leg_destroy(&up);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_register_reply_selector_ids)
{
	uint8_t id[16], relays[60];
	unsigned i;

	/* Empty list -> 16 zeros (server-built REGISTER_REPLY). */
	gmtp_cc_expected_id_from_relays(0, 0, id);
	for (i = 0; i < 16; i++)
		GMTP_CHECK_EQ_U(id[i], 0);

	/* One entry (relay-built reply): expected id is that entry. */
	memset(relays, 0, sizeof(relays));
	for (i = 0; i < 16; i++)
		relays[i] = (uint8_t)(0xA0 + i);
	gmtp_cc_expected_id_from_relays(relays, 1, id);
	GMTP_CHECK_MEM(id, relays, 16);

	/* Two further transit entries: expected id is the last one. */
	for (i = 0; i < 16; i++)
		relays[20 + i] = (uint8_t)(0xB0 + i);
	for (i = 0; i < 16; i++)
		relays[40 + i] = (uint8_t)(0xC0 + i);
	gmtp_cc_expected_id_from_relays(relays, 3, id);
	GMTP_CHECK_MEM(id, relays + 40, 16);
}

GMTP_TEST(test_udp_no_select_is_final)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state down;
	struct gmtp_cc_params params;
	uint8_t offer[32];
	uint8_t pref[2] = { 128, 0 };

	gmtp_cc_params_init(&params);
	params.rate_min = 1000;
	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_cc_register(core, &dummy_ops), GMTP_OK);
	{
		uint8_t allow[] = { 0, 128 };

		gmtp_cc_set_allowed(core, allow, 2);
	}
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(&down, core, 128, &params,
					 GMTP_CC_LEG_UNICAST, GMTP_CC_ROLE_RX, 0),
			GMTP_OK);
	gmtp_cc_leg_set_pref(&down, pref, 2, 0);
	GMTP_CHECK(gmtp_cc_leg_build_offer(&down, offer, sizeof(offer)) > 0);
	GMTP_CHECK_EQ_U(down.neg_state, GMTP_CC_NEG_OFFERED);
	gmtp_cc_leg_udp_no_select(&down);
	GMTP_CHECK_EQ_U(down.neg_state, GMTP_CC_NEG_FALLBACK);
	GMTP_CHECK_EQ_U(down.selected_ccid, 0);
	gmtp_cc_leg_destroy(&down);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_offer_retransmit_and_giveup)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state down;
	struct gmtp_cc_params params;
	uint8_t offer[32];
	uint8_t pref[2] = { 128, 0 };

	gmtp_cc_params_init(&params);
	params.rate_min = 1000;
	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_cc_register(core, &dummy_ops), GMTP_OK);
	{
		uint8_t allow[] = { 0, 128 };

		gmtp_cc_set_allowed(core, allow, 2);
	}
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(&down, core, 128, &params,
					 GMTP_CC_LEG_UNICAST, GMTP_CC_ROLE_RX, 0),
			GMTP_OK);
	gmtp_cc_leg_set_pref(&down, pref, 2, 0);
	GMTP_CHECK(gmtp_cc_leg_build_offer(&down, offer, sizeof(offer)) > 0);
	GMTP_CHECK_EQ_U(down.neg_state, GMTP_CC_NEG_OFFERED);
	gmtp_cc_leg_timer(&down, 1000000000ull);
	GMTP_CHECK_EQ_U(down.offer_retries, 1);
	gmtp_cc_leg_timer(&down, 2000000000ull);
	GMTP_CHECK_EQ_U(down.offer_retries, 2);
	gmtp_cc_leg_timer(&down, 3000000000ull);
	GMTP_CHECK_EQ_U(down.offer_retries, 3);
	gmtp_cc_leg_timer(&down, 4000000000ull);
	GMTP_CHECK_EQ_U(down.neg_state, GMTP_CC_NEG_FALLBACK);
	gmtp_cc_leg_destroy(&down);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_confirmation_timeout)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state up;
	struct gmtp_cc_params params;
	uint8_t pref[2] = { 128, 0 };

	gmtp_cc_params_init(&params);
	params.rate_min = 1000;
	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_cc_register(core, &dummy_ops), GMTP_OK);
	{
		uint8_t allow[] = { 0, 128 };

		gmtp_cc_set_allowed(core, allow, 2);
	}
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(&up, core, 128, &params,
					 GMTP_CC_LEG_UNICAST, GMTP_CC_ROLE_TX, 0),
			GMTP_OK);
	gmtp_cc_leg_set_pref(&up, pref, 2, 0);
	up.neg_state = GMTP_CC_NEG_SELECTED;
	up.selected_ccid = 128;
	gmtp_cc_leg_on_ack_feedback(&up, 0, 1000, 1);
	gmtp_cc_leg_on_ack_feedback(&up, 0, 1000, 2);
	GMTP_CHECK_EQ_U(up.neg_state, GMTP_CC_NEG_SELECTED);
	gmtp_cc_leg_on_ack_feedback(&up, 0, 1000, 3);
	GMTP_CHECK_EQ_U(up.neg_state, GMTP_CC_NEG_FALLBACK);
	GMTP_CHECK_EQ_U(up.events[GMTP_CC_EV_FAILED_CONFIRM], 1);
	gmtp_cc_leg_destroy(&up);
	gmtp_core_destroy(core);
}

/* ---------- 11.1 item 6: ABI ---------- */

GMTP_TEST(test_abi_sizes)
{
	struct gmtp_cc_params_user u;
	struct gmtp_cc_info i;

	GMTP_CHECK_EQ_U(sizeof(u), 88);
	GMTP_CHECK_EQ_U(sizeof(i), 72);
	GMTP_CHECK_EQ_U((unsigned)offsetof(struct gmtp_cc_params_user, rate_min), 64);
	GMTP_CHECK_EQ_U((unsigned)offsetof(struct gmtp_cc_params_user, ecn), 80);
	GMTP_CHECK_EQ_U((unsigned)offsetof(struct gmtp_cc_info, allowed_rate), 8);
}

/* ---------- 11.1 item 7: aggregation, floor, queue ---------- */

static int init_confirmed_dummy(struct gmtp_cc_leg_state *l, struct gmtp_core *core,
				const struct gmtp_cc_params *p)
{
	int rc = gmtp_cc_leg_init(l, core, 128, p, GMTP_CC_LEG_MCAST,
				  GMTP_CC_ROLE_TX, 0);

	if (rc != GMTP_OK)
		return rc;
	gmtp_cc_leg_set_rates(l, 40000, 0, 20000, 1000);
	l->ops_selected = &dummy_ops;
	l->selected_ccid = 128;
	/* Force confirmation / hand-over like a first FEEDBACK element. */
	{
		struct gmtp_cc_fb fb;

		memset(&fb, 0, sizeof(fb));
		fb.ccid = 128;
		fb.recv_rate = 20000;
		l->neg_state = GMTP_CC_NEG_SELECTED;
		gmtp_cc_leg_on_ack_feedback(l, &fb, 20000, 1);
	}
	return GMTP_OK;
}

GMTP_TEST(test_slots_floor_queue)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_params params;
	struct gmtp_hal_addr addr[10];
	int slot[10];
	unsigned i;
	uint32_t dropped;

	gmtp_cc_params_init(&params);
	params.rate_min = 10000;
	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_cc_register(core, &dummy_ops), GMTP_OK);
	{
		uint8_t allow[] = { 0, 128 };

		gmtp_cc_set_allowed(core, allow, 2);
	}
	GMTP_CHECK_EQ_U(init_confirmed_dummy(&l, core, &params), GMTP_OK);
	memset(addr, 0, sizeof(addr));
	for (i = 0; i < 10; i++) {
		addr[i].family = GMTP_HAL_AF_INET4;
		addr[i].bytes[0] = (uint8_t)(10 + i);
	}
	/* First 8 fit; 9th with small nclients is rejected; 10th with large
	 * nclients evicts the least representative. */
	for (i = 0; i < 8; i++)
		slot[i] = gmtp_cc_leg_reporter_add(&l, &addr[i], 1, (uint8_t)(i + 1));
	for (i = 0; i < 8; i++)
		GMTP_CHECK(slot[i] >= 0);
	GMTP_CHECK_EQ_U(gmtp_cc_leg_reporter_add(&l, &addr[8], 1, 1), GMTP_ENOMEM);
	GMTP_CHECK(gmtp_cc_leg_reporter_add(&l, &addr[9], 1, 20) >= 0);
	/* Slot 0 (nclients=1) should have been evicted. */
	{
		int found0 = 0, found9 = 0;

		for (i = 0; i < 8; i++) {
			if (l.slots[i].used &&
			    gmtp_addr_eq(&l.slots[i].addr, &addr[0]))
				found0 = 1;
			if (l.slots[i].used &&
			    gmtp_addr_eq(&l.slots[i].addr, &addr[9]))
				found9 = 1;
		}
		GMTP_CHECK(!found0);
		GMTP_CHECK(found9);
	}

	/* Floor exclusion of a legacy slot below rate_min for 8*srtt (>=2s). */
	l.slots[1].used = 1;
	l.slots[1].last.legacy_rate = 100; /* well below 10000 */
	l.slots[1].last.flags = GMTP_CC_FB_LEGACY;
	l.slots[1].last_fb_ns = 1;
	l.metrics.srtt_us = 1000;
	gmtp_cc_leg_timer(&l, 1);
	GMTP_CHECK(!l.slots[1].excluded);
	gmtp_cc_leg_timer(&l, 3000000000ull);
	GMTP_CHECK(l.slots[1].excluded);
	GMTP_CHECK(l.metrics.n_floor_excluded >= 1);

	/* Under-rate queue: 500 ms of 40000 B/s = 20000 bytes. */
	GMTP_CHECK_EQ_U(gmtp_cc_leg_queue_cap(&l), 20000);
	dropped = gmtp_cc_leg_queue_enqueue(&l, 1, 15000);
	GMTP_CHECK_EQ_U(dropped, 0);
	dropped = gmtp_cc_leg_queue_enqueue(&l, 2, 10000);
	GMTP_CHECK_EQ_U(dropped, 15000); /* head drop of the first packet */
	GMTP_CHECK_EQ_U(l.q_n, 1);

	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

/* ---------- 11.1 item 9: CCID-0 golden traces ---------- */

GMTP_TEST(test_ccid0_golden_mean_and_wrap)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_params params;
	struct gmtp_cc_fb fb;
	uint32_t seq[8];
	unsigned i;

	gmtp_cc_params_init(&params);
	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(&l, core, 0, &params,
					 GMTP_CC_LEG_MCAST, GMTP_CC_ROLE_TX, 0),
			GMTP_OK);
	gmtp_cc_leg_set_rates(&l, 80000, 0, 80000, 1000);
	/* Restart TX with the media rate as the starting required_tx. */
	l.ops_active->tx_init(&l.ctx, 0);

	memset(&fb, 0, sizeof(fb));
	fb.flags = GMTP_CC_FB_LEGACY;
	fb.legacy_rate = 40000;
	gmtp_cc_leg_feedback(&l, &fb, 1);
	fb.legacy_rate = 80000;
	gmtp_cc_leg_feedback(&l, &fb, 2);
	gmtp_cc_leg_timer(&l, 1000000000ull);
	/* mean of 40000 and 80000 = 60000 */
	seq[0] = gmtp_cc_leg_transm_r(&l);
	GMTP_CHECK_EQ_U(seq[0], 60000);

	/* No reports: halved, floor media/8 = 10000. */
	gmtp_cc_leg_timer(&l, 2000000000ull);
	seq[1] = gmtp_cc_leg_transm_r(&l);
	GMTP_CHECK_EQ_U(seq[1], 30000);
	gmtp_cc_leg_timer(&l, 3000000000ull);
	seq[2] = gmtp_cc_leg_transm_r(&l);
	GMTP_CHECK_EQ_U(seq[2], 15000);
	gmtp_cc_leg_timer(&l, 4000000000ull);
	seq[3] = gmtp_cc_leg_transm_r(&l);
	GMTP_CHECK_EQ_U(seq[3], 10000); /* floor */

	/* 32-bit wrap: one 0xFFFFFFFF reporter plus a small one. */
	fb.legacy_rate = 0xFFFFFFFFu;
	gmtp_cc_leg_feedback(&l, &fb, 5);
	fb.legacy_rate = 1;
	gmtp_cc_leg_feedback(&l, &fb, 6);
	gmtp_cc_leg_timer(&l, 5000000000ull);
	seq[4] = gmtp_cc_leg_transm_r(&l);
	/* sum wraps: 0xFFFFFFFF + 1 = 0, mean of 0/2 = 0, then floor 10000 */
	GMTP_CHECK_EQ_U(seq[4], 10000);

	/* Record the sequence for the #37 A1-style golden file. */
	for (i = 0; i < 5; i++)
		GMTP_CHECK(seq[i] > 0);

	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_ccid0_rx_no_element)
{
	struct gmtp_core *core = 0;
	struct gmtp_cc_leg_state l;
	struct gmtp_cc_fb fb;

	GMTP_CHECK_EQ_U(gmtp_core_create(0, &core), GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_cc_leg_init(&l, core, 0, 0,
					 GMTP_CC_LEG_UNICAST, GMTP_CC_ROLE_RX, 0),
			GMTP_OK);
	gmtp_cc_leg_data(&l, 1, 0, 1200, 0, 1000);
	l.ops_active->build_fb(&l.ctx, &fb, 2000000);
	/* No loss seen: transm_r is 0xFFFFFFFF, and no FEEDBACK element
	 * flags other than LEGACY. */
	GMTP_CHECK_EQ_U(fb.legacy_rate, 0xFFFFFFFFu);
	GMTP_CHECK(fb.flags & GMTP_CC_FB_LEGACY);
	GMTP_CHECK_EQ_U(gmtp_cc_leg_transm_r(&l), 0xFFFFFFFFu);
	gmtp_ccid0_rx_sample(&l.ctx, 80000, 1000);
	l.ops_active->build_fb(&l.ctx, &fb, 4000000);
	GMTP_CHECK(fb.legacy_rate != 0xFFFFFFFFu);
	GMTP_CHECK(fb.legacy_rate > 0);
	gmtp_cc_leg_destroy(&l);
	gmtp_core_destroy(core);
}

GMTP_TEST(test_socket_option_errors_core)
{
	struct gmtp_cc_params_user u;
	struct gmtp_cc_params p;

	memset(&u, 0, sizeof(u));
	u.struct_size = 80; /* too short */
	GMTP_CHECK_EQ_U(gmtp_cc_params_from_user(&p, &u), GMTP_EINVAL);
	u.struct_size = 88;
	u.reserved[0] = 1;
	GMTP_CHECK_EQ_U(gmtp_cc_params_from_user(&p, &u), GMTP_EINVAL);
	u.reserved[0] = 0;
	u.mask = ~GMTP_CC_P_ALL;
	GMTP_CHECK_EQ_U(gmtp_cc_params_from_user(&p, &u), GMTP_EINVAL);
	u.mask = 0;
	GMTP_CHECK_EQ_U(gmtp_cc_params_from_user(&p, &u), GMTP_OK);
}

int main(void)
{
	gmtp_mock_reset();
	GMTP_RUN(test_isqrt64);
	GMTP_RUN(test_icbrt64);
	GMTP_RUN(test_mul_q16_muldiv);
	GMTP_RUN(test_exp_rand_minmax);
	GMTP_RUN(test_wire_examples);
	GMTP_RUN(test_wire_malformed);
	GMTP_RUN(test_udp_opt_unknown_and_type21);
	GMTP_RUN(test_native_cc_packet_and_ack_ext);
	GMTP_RUN(test_legacy_safety);
	GMTP_RUN(test_registry_and_pref);
	GMTP_RUN(test_negotiation_unicast);
	GMTP_RUN(test_register_reply_selector_ids);
	GMTP_RUN(test_udp_no_select_is_final);
	GMTP_RUN(test_offer_retransmit_and_giveup);
	GMTP_RUN(test_confirmation_timeout);
	GMTP_RUN(test_abi_sizes);
	GMTP_RUN(test_slots_floor_queue);
	GMTP_RUN(test_ccid0_golden_mean_and_wrap);
	GMTP_RUN(test_ccid0_rx_no_element);
	GMTP_RUN(test_socket_option_errors_core);
	return GMTP_TEST_SUMMARY();
}
