/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * cc.c - CCID registry, per-leg dispatch, negotiation, reporter slots,
 * floor and under-rate queue (#138, docs/spec/congestion-control-ccid.md
 * Sections 6, 8 and 9).
 */
#include "gmtp/core.h"

static const struct gmtp_cc_ops *const gmtp_cc_builtin[] = {
	&gmtp_ccid0_ops,
	&gmtp_ccid1_ops,
	&gmtp_ccid2_ops,
	&gmtp_ccid3_ops,
	&gmtp_ccid4_ops
};

static int bit_is_set(const uint32_t *m, unsigned bit)
{
	return (m[bit >> 5] & (1u << (bit & 31u))) != 0;
}

static void bit_set(uint32_t *m, unsigned bit)
{
	m[bit >> 5] |= (1u << (bit & 31u));
}

void gmtp_cc_registry_init(struct gmtp_core *core)
{
	unsigned i;

	if (!core)
		return;
	gmtp_hal_memset(&core->cc, 0, sizeof(core->cc));
	core->cc.cc_default = GMTP_CCID_LEGACY;
	for (i = 0; i <= GMTP_CCID_LOWLAT; i++)
		bit_set(core->cc.allowed, i);
}

static const struct gmtp_cc_ops *find_builtin(uint8_t ccid)
{
	unsigned i;

	for (i = 0; i < sizeof(gmtp_cc_builtin) / sizeof(gmtp_cc_builtin[0]); i++)
		if (gmtp_cc_builtin[i] && gmtp_cc_builtin[i]->ccid == ccid)
			return gmtp_cc_builtin[i];
	return 0;
}

static int ops_ok(const struct gmtp_cc_ops *ops)
{
	if (!ops)
		return 0;
	if (ops->version != GMTP_CC_OPS_VERSION)
		return 0;
	if (ops->size < (uint16_t)sizeof(struct gmtp_cc_ops) &&
	    ops->size != (uint16_t)sizeof(struct gmtp_cc_ops))
		return 0;
	if (ops->tx_priv_size > GMTP_CC_TX_PRIV_MAX ||
	    ops->rep_priv_size > GMTP_CC_REP_PRIV_MAX ||
	    ops->rx_priv_size > GMTP_CC_RX_PRIV_MAX)
		return 0;
	if (!ops->validate_params || !ops->tx_init || !ops->on_feedback ||
	    !ops->on_nofeedback || !ops->rep_rate || !ops->pacing_rate ||
	    !ops->next_timer_ns || !ops->rx_init || !ops->on_data ||
	    !ops->fb_due || !ops->build_fb || !ops->legacy_rate ||
	    !ops->get_metrics)
		return 0;
	return 1;
}

int gmtp_cc_register(struct gmtp_core *core, const struct gmtp_cc_ops *ops)
{
	unsigned i;

	if (!core || !ops_ok(ops))
		return GMTP_EINVAL;
	if (ops->ccid < GMTP_CCID_EXP_MIN || ops->ccid > GMTP_CCID_EXP_MAX)
		return GMTP_EINVAL;
	if (gmtp_cc_find(core, ops->ccid))
		return GMTP_EEXIST;
	for (i = 0; i < GMTP_CC_MAX_EXTRA; i++) {
		if (!core->cc.extra[i]) {
			core->cc.extra[i] = ops;
			core->cc.extra_use[i] = 0;
			return GMTP_OK;
		}
	}
	return GMTP_ENOMEM;
}

int gmtp_cc_unregister(struct gmtp_core *core, uint8_t ccid)
{
	unsigned i;

	if (!core)
		return GMTP_EINVAL;
	for (i = 0; i < GMTP_CC_MAX_EXTRA; i++) {
		if (core->cc.extra[i] && core->cc.extra[i]->ccid == ccid) {
			if (core->cc.extra_use[i])
				return GMTP_EBUSY;
			core->cc.extra[i] = 0;
			return GMTP_OK;
		}
	}
	return GMTP_ENOENT;
}

const struct gmtp_cc_ops *gmtp_cc_find(const struct gmtp_core *core, uint8_t ccid)
{
	unsigned i;
	const struct gmtp_cc_ops *b = find_builtin(ccid);

	if (b)
		return b;
	if (!core)
		return 0;
	for (i = 0; i < GMTP_CC_MAX_EXTRA; i++)
		if (core->cc.extra[i] && core->cc.extra[i]->ccid == ccid)
			return core->cc.extra[i];
	return 0;
}

bool gmtp_cc_allowed(const struct gmtp_core *core, uint8_t ccid)
{
	if (ccid == GMTP_CCID_LEGACY)
		return 1;
	if (!core)
		return 0;
	return bit_is_set(core->cc.allowed, ccid) ? 1 : 0;
}

int gmtp_cc_set_allowed(struct gmtp_core *core, const uint8_t *ccids, unsigned n)
{
	uint32_t mask[8];
	unsigned i;

	if (!core)
		return GMTP_EINVAL;
	gmtp_hal_memset(mask, 0, sizeof(mask));
	bit_set(mask, GMTP_CCID_LEGACY);
	for (i = 0; i < n; i++) {
		if (!ccids)
			return GMTP_EINVAL;
		if (ccids[i] == GMTP_CCID_NONE)
			return GMTP_EINVAL;
		bit_set(mask, ccids[i]);
	}
	gmtp_hal_memcpy(core->cc.allowed, mask, sizeof(mask));
	return GMTP_OK;
}

int gmtp_cc_set_default(struct gmtp_core *core, uint8_t ccid)
{
	if (!core || !gmtp_cc_find(core, ccid) || !gmtp_cc_allowed(core, ccid))
		return GMTP_EINVAL;
	core->cc.cc_default = ccid;
	return GMTP_OK;
}

static void inc_use(struct gmtp_core *core, uint8_t ccid)
{
	unsigned i;

	if (!core)
		return;
	for (i = 0; i < GMTP_CC_MAX_EXTRA; i++)
		if (core->cc.extra[i] && core->cc.extra[i]->ccid == ccid) {
			core->cc.extra_use[i]++;
			return;
		}
}

static void dec_use(struct gmtp_core *core, uint8_t ccid)
{
	unsigned i;

	if (!core)
		return;
	for (i = 0; i < GMTP_CC_MAX_EXTRA; i++)
		if (core->cc.extra[i] && core->cc.extra[i]->ccid == ccid) {
			if (core->cc.extra_use[i])
				core->cc.extra_use[i]--;
			return;
		}
}

void gmtp_cc_params_init(struct gmtp_cc_params *p)
{
	if (!p)
		return;
	gmtp_hal_memset(p, 0, sizeof(*p));
	p->flags = GMTP_CC_F_FAST_CONV | GMTP_CC_F_HYSTART;
}

int gmtp_cc_params_from_user(struct gmtp_cc_params *p,
			     const struct gmtp_cc_params_user *u)
{
	const uint8_t *extra;
	size_t known = sizeof(struct gmtp_cc_params_user);
	size_t i;

	if (!p || !u)
		return GMTP_EINVAL;
	if (u->struct_size < known)
		return GMTP_EINVAL;
	extra = (const uint8_t *)u + known;
	for (i = 0; i < u->struct_size - known; i++)
		if (extra[i] != 0)
			return GMTP_EINVAL;
	if (u->reserved[0] | u->reserved[1] | u->reserved[2] |
	    u->reserved[3] | u->reserved[4])
		return GMTP_EINVAL;
	if ((u->mask & ~GMTP_CC_P_ALL) != 0)
		return GMTP_EINVAL;
	gmtp_cc_params_init(p);
	p->mask = u->mask;
	p->flags = u->flags;
	p->fb_interval_ms = u->fb_interval_ms;
	p->min_interval_us = u->min_interval_us;
	p->s_nominal = u->s_nominal;
	p->header_h = u->header_h;
	p->t_mbi_s = u->t_mbi_s;
	p->cubic_c_q10 = u->cubic_c_q10;
	p->cubic_beta_q16 = u->cubic_beta_q16;
	p->bbr_startup_gain_q16 = u->bbr_startup_gain_q16;
	p->bbr_loss_thresh_ppm = u->bbr_loss_thresh_ppm;
	p->bbr_beta_q16 = u->bbr_beta_q16;
	p->bbr_headroom_q16 = u->bbr_headroom_q16;
	p->nada_xref_us = u->nada_xref_us;
	p->nada_qth_us = u->nada_qth_us;
	p->rate_min = u->rate_min;
	p->rate_max = u->rate_max;
	p->ecn = u->ecn;
	p->ucc_mode = u->ucc_mode;
	p->probe_rtt = u->probe_rtt;
	return GMTP_OK;
}

void gmtp_cc_params_to_user(const struct gmtp_cc_params *p,
			    struct gmtp_cc_params_user *u)
{
	if (!p || !u)
		return;
	gmtp_hal_memset(u, 0, sizeof(*u));
	u->struct_size = (uint32_t)sizeof(*u);
	u->flags = p->flags;
	u->mask = p->mask;
	u->fb_interval_ms = p->fb_interval_ms;
	u->min_interval_us = p->min_interval_us;
	u->s_nominal = p->s_nominal;
	u->header_h = p->header_h;
	u->t_mbi_s = p->t_mbi_s;
	u->cubic_c_q10 = p->cubic_c_q10;
	u->cubic_beta_q16 = p->cubic_beta_q16;
	u->bbr_startup_gain_q16 = p->bbr_startup_gain_q16;
	u->bbr_loss_thresh_ppm = p->bbr_loss_thresh_ppm;
	u->bbr_beta_q16 = p->bbr_beta_q16;
	u->bbr_headroom_q16 = p->bbr_headroom_q16;
	u->nada_xref_us = p->nada_xref_us;
	u->nada_qth_us = p->nada_qth_us;
	u->rate_min = p->rate_min;
	u->rate_max = p->rate_max;
	u->ecn = p->ecn;
	u->ucc_mode = p->ucc_mode;
	u->probe_rtt = p->probe_rtt;
}

int gmtp_cc_pref_prepare(uint8_t *pref, uint8_t *n, int strict)
{
	unsigned i;

	if (!pref || !n)
		return GMTP_EINVAL;
	if (*n > GMTP_CC_MAX_PREF)
		return GMTP_EINVAL;
	for (i = 0; i < *n; i++) {
		unsigned j;

		if (pref[i] == GMTP_CCID_NONE)
			return GMTP_EINVAL;
		for (j = i + 1; j < *n; j++)
			if (pref[i] == pref[j])
				return GMTP_EINVAL;
	}
	if (!strict) {
		int has0 = 0;

		for (i = 0; i < *n; i++)
			if (pref[i] == GMTP_CCID_LEGACY)
				has0 = 1;
		if (!has0) {
			if (*n >= GMTP_CC_MAX_PREF)
				return GMTP_EINVAL;
			pref[*n] = GMTP_CCID_LEGACY;
			*n += 1;
		}
	}
	if (*n == 0) {
		pref[0] = GMTP_CCID_LEGACY;
		*n = 1;
	}
	return GMTP_OK;
}

static void seed_rng(struct gmtp_cc_ctx *c)
{
	gmtp_hal_random_bytes(&c->rng, sizeof(c->rng));
	if (c->rng == 0)
		c->rng = 1;
}

static void attach_priv(struct gmtp_cc_leg_state *l, const struct gmtp_cc_ops *ops)
{
	if (l->ctx.role == GMTP_CC_ROLE_TX)
		l->ctx.priv = l->tx_priv;
	else
		l->ctx.priv = l->rx_priv;
	l->ctx.ops = ops;
	l->ops_active = ops;
}

static int activate(struct gmtp_cc_leg_state *l, const struct gmtp_cc_ops *ops,
		    uint64_t now_ns, int seed_start)
{
	if (!ops)
		return GMTP_EINVAL;
	if (l->ctx.role == GMTP_CC_ROLE_TX) {
		if (ops->tx_priv_size > GMTP_CC_TX_PRIV_MAX)
			return GMTP_EINVAL;
		gmtp_hal_memset(l->tx_priv, 0, sizeof(l->tx_priv));
		gmtp_hal_memset(l->rep_priv, 0, sizeof(l->rep_priv));
	} else {
		if (ops->rx_priv_size > GMTP_CC_RX_PRIV_MAX)
			return GMTP_EINVAL;
		gmtp_hal_memset(l->rx_priv, 0, sizeof(l->rx_priv));
	}
	attach_priv(l, ops);
	if (!seed_start) {
		l->ctx.start_rate = 0;
		l->ctx.start_srtt_us = 0;
	}
	if (l->ctx.role == GMTP_CC_ROLE_TX)
		ops->tx_init(&l->ctx, now_ns);
	else
		ops->rx_init(&l->ctx, now_ns);
	return GMTP_OK;
}

int gmtp_cc_leg_init(struct gmtp_cc_leg_state *l, struct gmtp_core *core,
		     uint8_t ccid, const struct gmtp_cc_params *p,
		     uint8_t leg, uint8_t role, uint64_t now_ns)
{
	const struct gmtp_cc_ops *ops;
	int rc;

	if (!l)
		return GMTP_EINVAL;
	gmtp_hal_memset(l, 0, sizeof(*l));
	l->core = core;
	if (core && ccid == GMTP_CCID_NONE)
		ccid = core->cc.cc_default;
	if (ccid == GMTP_CCID_NONE)
		ccid = GMTP_CCID_LEGACY;
	ops = gmtp_cc_find(core, ccid);
	if (!ops)
		return GMTP_ENOENT;
	if (core && !gmtp_cc_allowed(core, ccid))
		return GMTP_ENOTSUP;
	if (p) {
		if ((p->mask & ~GMTP_CC_P_ALL) != 0)
			return GMTP_EINVAL;
		l->params = *p;
	} else {
		gmtp_cc_params_init(&l->params);
	}
	l->ctx.params = &l->params;
	l->ctx.leg = leg;
	l->ctx.role = role;
	l->ctx.mss = 1200;
	l->selected_ccid = ccid;
	l->pref[0] = ccid;
	l->n_pref = 1;
	if (p && (p->flags & GMTP_CC_PREF_STRICT))
		l->strict = 1;
	rc = ops->validate_params(&l->params, l->ctx.media_rate,
				  l->ctx.max_tx_rate);
	if (rc != GMTP_OK)
		return rc;
	/* Non-zero CCIDs require a floor once media_rate is known; if both
	 * rate_min and media_rate are unset, reject (Section 6.3 rule 7). */
	if (ccid != GMTP_CCID_LEGACY && l->params.rate_min == 0 &&
	    l->ctx.media_rate == 0)
		return GMTP_EINVAL;
	seed_rng(&l->ctx);
	/* Always start on CCID-0 until confirmation of a non-zero CCID. */
	l->ops_selected = ops;
	inc_use(core, ccid);
	rc = activate(l, &gmtp_ccid0_ops, now_ns, 0);
	if (rc != GMTP_OK) {
		dec_use(core, ccid);
		return rc;
	}
	if (ccid == GMTP_CCID_LEGACY)
		l->neg_state = GMTP_CC_NEG_CONFIRMED;
	else
		l->neg_state = GMTP_CC_NEG_IDLE;
	return GMTP_OK;
}

void gmtp_cc_leg_destroy(struct gmtp_cc_leg_state *l)
{
	if (!l)
		return;
	if (l->ops_selected)
		dec_use(l->core, l->ops_selected->ccid);
	gmtp_hal_memset(l, 0, sizeof(*l));
}

void gmtp_cc_leg_set_ids(struct gmtp_cc_leg_state *l,
			 const uint8_t self_id[GMTP_CC_SELECTOR_LEN],
			 const uint8_t expected_id[GMTP_CC_SELECTOR_LEN])
{
	if (!l)
		return;
	if (self_id)
		gmtp_hal_memcpy(l->self_id, self_id, GMTP_CC_SELECTOR_LEN);
	if (expected_id)
		gmtp_hal_memcpy(l->expected_id, expected_id,
				GMTP_CC_SELECTOR_LEN);
}

void gmtp_cc_leg_set_pref(struct gmtp_cc_leg_state *l,
			  const uint8_t *pref, uint8_t n, int strict)
{
	if (!l || !pref)
		return;
	if (n > GMTP_CC_MAX_PREF)
		n = GMTP_CC_MAX_PREF;
	gmtp_hal_memcpy(l->pref, pref, n);
	l->n_pref = n;
	l->strict = strict ? 1 : 0;
	(void)gmtp_cc_pref_prepare(l->pref, &l->n_pref, l->strict);
}

void gmtp_cc_leg_set_rates(struct gmtp_cc_leg_state *l,
			   uint64_t media_rate, uint64_t max_tx_rate,
			   uint64_t start_rate, uint32_t start_srtt_us)
{
	if (!l)
		return;
	if (media_rate && media_rate != 0xFFFFFFFFull)
		l->ctx.media_rate = media_rate;
	l->ctx.max_tx_rate = max_tx_rate;
	l->ctx.start_rate = start_rate;
	l->ctx.start_srtt_us = start_srtt_us;
}

void gmtp_cc_leg_set_ecn_cap(struct gmtp_cc_leg_state *l, int has_cap)
{
	if (l)
		l->has_ecn_cap = has_cap ? 1 : 0;
}

uint64_t gmtp_cc_leg_floor(const struct gmtp_cc_leg_state *l)
{
	if (!l)
		return 0;
	if (l->params.rate_min)
		return l->params.rate_min;
	if (l->ctx.media_rate)
		return gmtp_cc_div64(l->ctx.media_rate, 4);
	return 0;
}

static uint64_t clamp_rate(const struct gmtp_cc_leg_state *l, uint64_t r)
{
	uint64_t fl, cap;

	if (!l || l->selected_ccid == GMTP_CCID_LEGACY ||
	    l->neg_state != GMTP_CC_NEG_CONFIRMED)
		return r;
	fl = gmtp_cc_leg_floor(l);
	if (fl && r < fl)
		r = fl;
	cap = l->params.rate_max ? l->params.rate_max : l->ctx.max_tx_rate;
	if (cap && r > cap)
		r = cap;
	return r;
}

static int slot_stale(const struct gmtp_cc_leg_state *l, unsigned i,
		      uint64_t now_ns)
{
	uint64_t iv;

	if (!l->slots[i].used)
		return 1;
	iv = 4ull * 1000000ull; /* 4 s default no-feedback interval */
	if (l->ops_active && l->ops_active->next_timer_ns) {
		uint64_t due = l->ops_active->next_timer_ns(&l->ctx, now_ns);

		if (due > now_ns)
			iv = due - now_ns;
	}
	return (now_ns - l->slots[i].last_fb_ns) > iv * 2;
}

static uint64_t slot_rate(const struct gmtp_cc_reporter_slot *s)
{
	if (s->confirmed && !(s->last.flags & GMTP_CC_FB_LEGACY))
		return s->last.recv_rate;
	return s->last.legacy_rate;
}

static void update_exclusion(struct gmtp_cc_leg_state *l, uint64_t now_ns)
{
	unsigned i;
	uint64_t fl = gmtp_cc_leg_floor(l);
	uint32_t srtt = l->metrics.srtt_us ? l->metrics.srtt_us : 1000;
	uint64_t hold_ns;

	if (l->selected_ccid == GMTP_CCID_LEGACY || !fl)
		return;
	/* 8 * srtt, at least 2 s. */
	hold_ns = (uint64_t)srtt * 8ull * 1000ull;
	if (hold_ns < 2000000000ull)
		hold_ns = 2000000000ull;
	for (i = 0; i < GMTP_CC_MAX_REPORTERS; i++) {
		struct gmtp_cc_reporter_slot *s = &l->slots[i];
		uint64_t r;

		if (!s->used)
			continue;
		r = slot_rate(s);
		if (r == 0xFFFFFFFFull)
			r = fl;
		if (r < fl) {
			s->above_since_ns = 0;
			if (!s->below_since_ns)
				s->below_since_ns = now_ns;
			if (!s->excluded && now_ns - s->below_since_ns >= hold_ns) {
				s->excluded = 1;
				l->metrics.n_floor_excluded++;
			}
		} else {
			s->below_since_ns = 0;
			if (!s->above_since_ns)
				s->above_since_ns = now_ns;
			if (s->excluded && now_ns - s->above_since_ns >= hold_ns)
				s->excluded = 0;
		}
	}
}

static uint64_t legacy_cap(const struct gmtp_cc_leg_state *l, uint64_t now_ns)
{
	unsigned i;
	uint64_t cap = UINT64_MAX;

	for (i = 0; i < GMTP_CC_MAX_REPORTERS; i++) {
		const struct gmtp_cc_reporter_slot *s = &l->slots[i];
		uint32_t lr;

		if (!s->used || s->excluded || slot_stale(l, i, now_ns))
			continue;
		if (s->confirmed && !(s->last.flags & GMTP_CC_FB_LEGACY))
			continue;
		lr = s->last.legacy_rate;
		if (lr == 0 || lr == 0xFFFFFFFFu)
			continue;
		if ((uint64_t)lr < cap)
			cap = lr;
	}
	return cap;
}

void gmtp_cc_leg_feedback(struct gmtp_cc_leg_state *l, const struct gmtp_cc_fb *fb,
			  uint64_t now_ns)
{
	struct gmtp_cc_fb tmp;

	if (!l || !fb || !l->ops_active)
		return;
	tmp = *fb;
	if (l->ctx.role == GMTP_CC_ROLE_TX && l->ctx.leg == GMTP_CC_LEG_MCAST &&
	    tmp.reporter < GMTP_CC_MAX_REPORTERS &&
	    l->slots[tmp.reporter].used) {
		l->slots[tmp.reporter].last = tmp;
		l->slots[tmp.reporter].last_fb_ns = now_ns;
		if (tmp.flags & GMTP_CC_FB_LEGACY)
			;
		else if (tmp.ccid == l->selected_ccid &&
			 l->neg_state == GMTP_CC_NEG_SELECTED)
			l->slots[tmp.reporter].confirmed = 1;
	}
	l->ops_active->on_feedback(&l->ctx, &tmp, now_ns);
	l->metrics.n_feedback++;
	update_exclusion(l, now_ns);
}

void gmtp_cc_leg_sent(struct gmtp_cc_leg_state *l, uint32_t bytes, bool app_limited,
		      uint64_t now_ns)
{
	if (l && l->ops_active && l->ops_active->on_sent)
		l->ops_active->on_sent(&l->ctx, bytes, app_limited, now_ns);
}

void gmtp_cc_leg_data(struct gmtp_cc_leg_state *l, uint32_t seq, uint32_t tstamp_ms,
		      uint32_t bytes, uint8_t ecn, uint64_t now_ns)
{
	if (l && l->ops_active)
		l->ops_active->on_data(&l->ctx, seq, tstamp_ms, bytes, ecn, now_ns);
}

void gmtp_cc_leg_timer(struct gmtp_cc_leg_state *l, uint64_t now_ns)
{
	if (!l)
		return;
	/* Native OFFER retransmission: 1 s, at most 3 extra times (4 total). */
	if (l->neg_state == GMTP_CC_NEG_OFFERED && l->offer_nonce) {
		if (now_ns - l->offer_last_ns >= 1000000000ull) {
			if (l->offer_retries < 3) {
				l->offer_retries++;
				l->offer_last_ns = now_ns;
			} else {
				l->neg_state = l->strict ? GMTP_CC_NEG_REJECTED
							 : GMTP_CC_NEG_FALLBACK;
				l->selected_ccid = GMTP_CCID_LEGACY;
			}
		}
	}
	if (!l->ops_active)
		return;
	if (l->ctx.role == GMTP_CC_ROLE_TX)
		l->ops_active->on_nofeedback(&l->ctx, now_ns);
	l->metrics.n_nofeedback++;
	update_exclusion(l, now_ns);
}

bool gmtp_cc_leg_fb_due(const struct gmtp_cc_leg_state *l, uint64_t now_ns)
{
	if (!l || !l->ops_active || !l->ops_active->fb_due)
		return 0;
	return l->ops_active->fb_due(&l->ctx, now_ns);
}

int gmtp_cc_leg_build_fb(struct gmtp_cc_leg_state *l, struct gmtp_cc_fb *out,
			 uint64_t now_ns)
{
	if (!l || !out || !l->ops_active || !l->ops_active->build_fb)
		return GMTP_EINVAL;
	l->ops_active->build_fb(&l->ctx, out, now_ns);
	return GMTP_OK;
}

uint64_t gmtp_cc_leg_next_timer_ns(const struct gmtp_cc_leg_state *l,
				   uint64_t now_ns)
{
	if (!l || !l->ops_active || !l->ops_active->next_timer_ns)
		return 0;
	return l->ops_active->next_timer_ns(&l->ctx, now_ns);
}

uint64_t gmtp_cc_leg_rate(const struct gmtp_cc_leg_state *l)
{
	uint64_t r, cap;

	if (!l || !l->ops_active)
		return 0;
	r = l->ops_active->rep_rate(&l->ctx);
	if (l->selected_ccid != GMTP_CCID_LEGACY &&
	    l->neg_state == GMTP_CC_NEG_CONFIRMED) {
		cap = legacy_cap(l, 0);
		if (cap != UINT64_MAX && r > cap)
			r = cap;
		r = clamp_rate(l, r);
		/* If every slot is excluded, run at the floor. */
		{
			unsigned i, used = 0, excl = 0;

			for (i = 0; i < GMTP_CC_MAX_REPORTERS; i++) {
				if (!l->slots[i].used)
					continue;
				used++;
				if (l->slots[i].excluded)
					excl++;
			}
			if (used && used == excl) {
				uint64_t fl = gmtp_cc_leg_floor(l);

				if (fl)
					r = fl;
			}
		}
	}
	return r;
}

uint64_t gmtp_cc_leg_pacing(const struct gmtp_cc_leg_state *l)
{
	uint64_t r;

	if (!l || !l->ops_active)
		return 0;
	r = l->ops_active->pacing_rate(&l->ctx);
	return clamp_rate(l, r);
}

uint32_t gmtp_cc_leg_transm_r(const struct gmtp_cc_leg_state *l)
{
	uint64_t r;
	uint32_t v;

	if (!l || !l->ops_active)
		return 0;
	if (l->ctx.role == GMTP_CC_ROLE_RX)
		return l->ops_active->legacy_rate(&l->ctx);
	r = gmtp_cc_leg_rate(l);
	if (r >= 0xFFFFFFFFull)
		return (l->selected_ccid == GMTP_CCID_LEGACY) ? 0xFFFFFFFFu
							      : 0xFFFFFFFEu;
	v = (uint32_t)r;
	if (v == 0xFFFFFFFFu && l->selected_ccid != GMTP_CCID_LEGACY)
		return 0xFFFFFFFEu;
	return v;
}

int gmtp_cc_leg_reporter_add(struct gmtp_cc_leg_state *l, const struct gmtp_hal_addr *a,
			     bool offered, uint8_t nclients)
{
	unsigned i, worst = GMTP_CC_MAX_REPORTERS;
	uint8_t worst_n = 255;
	uint64_t worst_el = UINT64_MAX;

	if (!l || !a)
		return GMTP_EINVAL;
	for (i = 0; i < GMTP_CC_MAX_REPORTERS; i++) {
		if (l->slots[i].used &&
		    gmtp_addr_eq(&l->slots[i].addr, a)) {
			l->slots[i].nclients = nclients;
			l->slots[i].offered = offered ? 1 : 0;
			return (int)i;
		}
	}
	for (i = 0; i < GMTP_CC_MAX_REPORTERS; i++) {
		if (!l->slots[i].used) {
			gmtp_hal_memset(&l->slots[i], 0, sizeof(l->slots[i]));
			l->slots[i].used = 1;
			l->slots[i].addr = *a;
			l->slots[i].offered = offered ? 1 : 0;
			l->slots[i].nclients = nclients;
			l->slots[i].elected_ns = l->ctx.rng; /* unique-ish order */
			/* Use a monotonic election stamp from n_slots. */
			l->slots[i].elected_ns = (uint64_t)l->n_slots + 1;
			l->n_slots++;
			l->ctx.n_reporters = l->n_slots;
			if (l->ops_active && l->ops_active->rep_init)
				l->ops_active->rep_init(&l->ctx, i, 0);
			return (int)i;
		}
		/* Track the least representative: smallest nclients, then
		 * latest election (we evict that one). */
		if (l->slots[i].nclients < worst_n ||
		    (l->slots[i].nclients == worst_n &&
		     l->slots[i].elected_ns > worst_el)) {
			worst = i;
			worst_n = l->slots[i].nclients;
			worst_el = l->slots[i].elected_ns;
		}
	}
	/* All full: keep the 8 most representative (largest nclients,
	 * then earliest election). */
	if (worst >= GMTP_CC_MAX_REPORTERS)
		return GMTP_ENOMEM;
	if (nclients < worst_n ||
	    (nclients == worst_n))
		return GMTP_ENOMEM;
	gmtp_cc_leg_reporter_del(l, worst);
	return gmtp_cc_leg_reporter_add(l, a, offered, nclients);
}

void gmtp_cc_leg_reporter_del(struct gmtp_cc_leg_state *l, unsigned slot)
{
	if (!l || slot >= GMTP_CC_MAX_REPORTERS)
		return;
	if (l->slots[slot].used) {
		gmtp_hal_memset(&l->slots[slot], 0, sizeof(l->slots[slot]));
		if (l->n_slots)
			l->n_slots--;
		l->ctx.n_reporters = l->n_slots;
	}
}

int gmtp_cc_leg_build_offer(struct gmtp_cc_leg_state *l, uint8_t *buf, size_t len)
{
	struct gmtp_cc_offer o;
	uint32_t nonce;
	uint8_t n = 0;
	unsigned i;

	if (!l || !buf)
		return GMTP_EINVAL;
	gmtp_hal_memset(&o, 0, sizeof(o));
	for (i = 0; i < l->n_pref && n < GMTP_CC_MAX_PREF; i++) {
		if (!gmtp_cc_find(l->core, l->pref[i]))
			continue;
		if (!gmtp_cc_allowed(l->core, l->pref[i]))
			continue;
		/* Do not offer a CCID that validate_params would reject. */
		if (l->pref[i] != GMTP_CCID_LEGACY &&
		    l->params.rate_min == 0 && l->ctx.media_rate == 0)
			continue;
		o.ccids[n++] = l->pref[i];
	}
	if (n == 0) {
		o.ccids[0] = GMTP_CCID_LEGACY;
		n = 1;
	}
	o.n = n;
	if (l->has_ecn_cap)
		o.flags |= GMTP_CC_OFFER_F_ECN;
	if (l->has_ecn_cap && l->params.ecn == 2)
		o.flags |= GMTP_CC_OFFER_F_L4S;
	{
		unsigned tries = 0;

		do {
			gmtp_hal_random_bytes(&nonce, sizeof(nonce));
		} while (nonce == 0 && ++tries < 8);
		if (nonce == 0)
			nonce = 1u;
	}
	o.nonce = nonce;
	l->offer_nonce = nonce;
	if (l->neg_state == GMTP_CC_NEG_IDLE ||
	    l->neg_state == GMTP_CC_NEG_OFFERED)
		l->neg_state = GMTP_CC_NEG_OFFERED;
	l->offer_last_ns = 0;
	return gmtp_cc_wire_build_offer(&o, buf, len);
}

static int pref_has(const uint8_t *p, uint8_t n, uint8_t ccid)
{
	uint8_t i;

	for (i = 0; i < n; i++)
		if (p[i] == ccid)
			return 1;
	return 0;
}

int gmtp_cc_leg_on_offer(struct gmtp_cc_leg_state *l, const uint8_t *el, size_t len,
			 const uint8_t self_id[16], uint8_t *sel, size_t sel_len)
{
	struct gmtp_cc_offer o;
	struct gmtp_cc_select s;
	unsigned i;
	uint8_t chosen = GMTP_CCID_LEGACY;
	uint8_t flags = 0;

	if (!l || !sel)
		return GMTP_EINVAL;
	if (gmtp_cc_wire_parse_offer(el, len, &o) < 0) {
		l->events[GMTP_CC_EV_MALFORMED]++;
		return GMTP_EINVAL;
	}
	/* Server priority: first of *our* list that is in the offer and allowed. */
	for (i = 0; i < l->n_pref; i++) {
		if (!pref_has(o.ccids, o.n, l->pref[i]))
			continue;
		if (!gmtp_cc_find(l->core, l->pref[i]))
			continue;
		if (!gmtp_cc_allowed(l->core, l->pref[i]))
			continue;
		if (l->ctx.leg == GMTP_CC_LEG_MCAST) {
			const struct gmtp_cc_ops *op = gmtp_cc_find(l->core, l->pref[i]);

			if (op && !(op->flags & GMTP_CC_OPS_F_MCAST_OK) &&
			    l->pref[i] != GMTP_CCID_LEGACY)
				continue;
		}
		chosen = l->pref[i];
		break;
	}
	if (i == l->n_pref && !pref_has(o.ccids, o.n, chosen))
		flags |= GMTP_CC_SEL_F_REJECT;
	/* Multicast: SELECT names the already-fixed leg CCID. */
	if (l->ctx.leg == GMTP_CC_LEG_MCAST && l->selected_ccid != GMTP_CCID_NONE) {
		chosen = l->selected_ccid;
		if (!pref_has(o.ccids, o.n, chosen))
			flags |= GMTP_CC_SEL_F_REJECT;
	}
	if ((o.flags & GMTP_CC_OFFER_F_ECN) && l->has_ecn_cap &&
	    l->params.ecn != 0)
		flags |= GMTP_CC_SEL_F_ECN;
	if ((o.flags & GMTP_CC_OFFER_F_L4S) && (flags & GMTP_CC_SEL_F_ECN) &&
	    l->params.ecn == 2)
		flags |= GMTP_CC_SEL_F_L4S;
	gmtp_hal_memset(&s, 0, sizeof(s));
	s.ccid = (flags & GMTP_CC_SEL_F_REJECT) ? chosen : chosen;
	if (flags & GMTP_CC_SEL_F_REJECT)
		s.ccid = chosen ? chosen : GMTP_CCID_LEGACY;
	s.flags = flags;
	s.fb_interval_ms = (uint16_t)l->params.fb_interval_ms;
	s.nonce = o.nonce;
	if (self_id)
		gmtp_hal_memcpy(s.selector_id, self_id, GMTP_CC_SELECTOR_LEN);
	else
		gmtp_hal_memcpy(s.selector_id, l->self_id, GMTP_CC_SELECTOR_LEN);
	if (!(flags & GMTP_CC_SEL_F_REJECT)) {
		l->selected_ccid = chosen;
		l->ops_selected = gmtp_cc_find(l->core, chosen);
		l->neg_state = GMTP_CC_NEG_SELECTED;
		l->acks_without_elem = 0;
	}
	return gmtp_cc_wire_build_select(&s, sel, sel_len);
}

int gmtp_cc_leg_on_select(struct gmtp_cc_leg_state *l, const uint8_t *el, size_t len,
			  const uint8_t expected_id[16])
{
	struct gmtp_cc_select s;
	const uint8_t *exp;
	int native_id = 1;

	if (!l)
		return GMTP_EINVAL;
	if (gmtp_cc_wire_parse_select(el, len, &s) < 0) {
		l->events[GMTP_CC_EV_MALFORMED]++;
		return GMTP_EINVAL;
	}
	if (s.nonce != l->offer_nonce) {
		l->events[GMTP_CC_EV_IGNORED_SELECT]++;
		return GMTP_EINVAL;
	}
	if (!(s.flags & GMTP_CC_SEL_F_REJECT) &&
	    !pref_has(l->pref, l->n_pref, s.ccid)) {
		l->events[GMTP_CC_EV_IGNORED_SELECT]++;
		return GMTP_EINVAL;
	}
	exp = expected_id ? expected_id : l->expected_id;
	/* expected_id of all 0xFF means "UDP / skip id check". */
	if (exp) {
		unsigned z = 0, i;

		for (i = 0; i < GMTP_CC_SELECTOR_LEN; i++)
			if (exp[i] == 0xFFu)
				z++;
		if (z == GMTP_CC_SELECTOR_LEN)
			native_id = 0;
	}
	if (native_id &&
	    gmtp_hal_memcmp(s.selector_id, exp, GMTP_CC_SELECTOR_LEN) != 0) {
		l->events[GMTP_CC_EV_IGNORED_SELECT]++;
		return GMTP_EINVAL;
	}
	if (s.flags & GMTP_CC_SEL_F_REJECT) {
		l->neg_state = l->strict ? GMTP_CC_NEG_REJECTED
					 : GMTP_CC_NEG_FALLBACK;
		l->selected_ccid = GMTP_CCID_LEGACY;
		return GMTP_OK;
	}
	l->selected_ccid = s.ccid;
	l->ops_selected = gmtp_cc_find(l->core, s.ccid);
	if (s.flags & GMTP_CC_SEL_F_ECN)
		l->params.ecn = (s.flags & GMTP_CC_SEL_F_L4S) ? 2 : 1;
	else
		l->params.ecn = 0;
	if (s.fb_interval_ms)
		l->params.fb_interval_ms = s.fb_interval_ms;
	if (l->ctx.role == GMTP_CC_ROLE_RX && l->ops_selected) {
		if (l->ops_selected != l->ops_active)
			(void)activate(l, l->ops_selected, gmtp_hal_now_ns(), 0);
		l->neg_state = GMTP_CC_NEG_CONFIRMED;
	} else {
		l->neg_state = GMTP_CC_NEG_SELECTED;
	}
	return GMTP_OK;
}

static void confirm_tx(struct gmtp_cc_leg_state *l, uint64_t now_ns)
{
	uint64_t cur;

	if (!l->ops_selected || l->ops_selected->ccid == GMTP_CCID_LEGACY) {
		l->neg_state = GMTP_CC_NEG_CONFIRMED;
		return;
	}
	cur = l->ops_active ? l->ops_active->rep_rate(&l->ctx) : 0;
	if (!l->ctx.start_rate)
		l->ctx.start_rate = cur;
	(void)activate(l, l->ops_selected, now_ns, 1);
	l->neg_state = GMTP_CC_NEG_CONFIRMED;
}

void gmtp_cc_leg_on_ack_feedback(struct gmtp_cc_leg_state *l,
				 const struct gmtp_cc_fb *elem_or_null,
				 uint32_t transm_r, uint64_t now_ns)
{
	struct gmtp_cc_fb fb;

	if (!l)
		return;
	gmtp_hal_memset(&fb, 0, sizeof(fb));
	if (elem_or_null && elem_or_null->ccid == l->selected_ccid) {
		if (l->neg_state == GMTP_CC_NEG_SELECTED) {
			l->acks_without_elem = 0;
			confirm_tx(l, now_ns);
			gmtp_cc_leg_feedback(l, elem_or_null, now_ns);
			return;
		}
		if (l->neg_state == GMTP_CC_NEG_CONFIRMED &&
		    l->selected_ccid != GMTP_CCID_LEGACY) {
			gmtp_cc_leg_feedback(l, elem_or_null, now_ns);
			return;
		}
	}
	if (l->neg_state == GMTP_CC_NEG_SELECTED) {
		l->acks_without_elem++;
		if (l->acks_without_elem >= 3) {
			l->neg_state = GMTP_CC_NEG_FALLBACK;
			l->selected_ccid = GMTP_CCID_LEGACY;
			l->events[GMTP_CC_EV_FAILED_CONFIRM]++;
		}
	}
	fb.flags = GMTP_CC_FB_LEGACY;
	fb.legacy_rate = transm_r;
	fb.ccid = GMTP_CCID_LEGACY;
	gmtp_cc_leg_feedback(l, &fb, now_ns);
}

void gmtp_cc_leg_udp_no_select(struct gmtp_cc_leg_state *l)
{
	if (!l)
		return;
	l->udp_final = 1;
	if (l->neg_state == GMTP_CC_NEG_OFFERED ||
	    l->neg_state == GMTP_CC_NEG_IDLE) {
		l->neg_state = l->strict ? GMTP_CC_NEG_REJECTED
					 : GMTP_CC_NEG_FALLBACK;
		l->selected_ccid = GMTP_CCID_LEGACY;
	}
}

void gmtp_cc_leg_get_metrics(const struct gmtp_cc_leg_state *l,
			     struct gmtp_cc_metrics *m)
{
	if (!m)
		return;
	gmtp_hal_memset(m, 0, sizeof(*m));
	if (!l || !l->ops_active)
		return;
	l->ops_active->get_metrics(&l->ctx, m);
	m->allowed_rate = gmtp_cc_leg_rate(l);
	m->pacing_rate = gmtp_cc_leg_pacing(l);
	m->ccid = (l->neg_state == GMTP_CC_NEG_CONFIRMED) ?
		  l->selected_ccid : GMTP_CCID_LEGACY;
	m->n_floor_excluded = l->metrics.n_floor_excluded;
	m->n_feedback = l->metrics.n_feedback;
	m->n_nofeedback = l->metrics.n_nofeedback;
}

void gmtp_cc_leg_get_info(const struct gmtp_cc_leg_state *l,
			  struct gmtp_cc_info *info)
{
	struct gmtp_cc_metrics m;

	if (!info)
		return;
	gmtp_hal_memset(info, 0, sizeof(*info));
	info->struct_size = (uint32_t)sizeof(*info);
	gmtp_cc_leg_get_metrics(l, &m);
	info->ccid = m.ccid;
	info->ecn = l ? l->params.ecn : 0;
	info->state = m.state;
	info->flags = m.flags;
	info->allowed_rate = m.allowed_rate;
	info->pacing_rate = m.pacing_rate;
	info->recv_rate = m.recv_rate;
	info->srtt_us = m.srtt_us;
	info->min_rtt_us = m.min_rtt_us;
	info->qdelay_us = m.qdelay_us;
	info->loss_ppm = m.loss_ppm;
	info->ce_ppm = m.ce_ppm;
	info->n_feedback = m.n_feedback;
	info->n_nofeedback = m.n_nofeedback;
	info->n_cong_events = m.n_cong_events;
	info->n_floor_excluded = m.n_floor_excluded;
	info->limiting_reporter = m.limiting_reporter;
}

uint32_t gmtp_cc_leg_queue_cap(const struct gmtp_cc_leg_state *l)
{
	uint64_t mr;

	if (!l)
		return 0;
	mr = l->ctx.media_rate;
	if (!mr)
		return 0;
	/* 500 ms of media at media_rate: media_rate / 2 bytes. */
	mr = gmtp_cc_div64(mr, 2);
	return mr > 0xFFFFFFFFull ? 0xFFFFFFFEu : (uint32_t)mr;
}

uint32_t gmtp_cc_leg_queue_enqueue(struct gmtp_cc_leg_state *l,
				   uint32_t seq, uint32_t bytes)
{
	uint32_t cap, dropped = 0;

	if (!l || !bytes)
		return 0;
	if (l->selected_ccid == GMTP_CCID_LEGACY)
		return 0;
	cap = gmtp_cc_leg_queue_cap(l);
	if (!cap)
		return 0;
	while (l->q_n && l->q_bytes + bytes > cap) {
		struct gmtp_cc_qent *e = &l->q[l->q_head];

		l->q_bytes -= e->bytes;
		dropped += e->bytes;
		l->q_head = (l->q_head + 1u) % GMTP_CC_Q_MAX;
		l->q_n--;
		l->q_drops++;
		l->events[GMTP_CC_EV_QUEUE_DROP]++;
	}
	if (l->q_n < GMTP_CC_Q_MAX) {
		unsigned t = (l->q_head + l->q_n) % GMTP_CC_Q_MAX;

		l->q[t].bytes = bytes;
		l->q[t].seq = seq;
		l->q_n++;
		l->q_bytes += bytes;
	} else {
		dropped += bytes;
		l->q_drops++;
		l->events[GMTP_CC_EV_QUEUE_DROP]++;
	}
	return dropped;
}
