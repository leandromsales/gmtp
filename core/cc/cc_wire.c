/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * cc_wire.c - parse and build CC elements, the native CC packet
 * variable part, the ACK/FEEDBACK extension and UDP option 0x85
 * (docs/spec/congestion-control-ccid.md Section 8). Bounds-checked,
 * no allocation. Multi-octet fields are big-endian.
 */
#include "gmtp/cc.h"

static uint16_t ld16be(const uint8_t *b)
{
	return (uint16_t)(((uint16_t)b[0] << 8) | b[1]);
}

static uint32_t ld32be(const uint8_t *b)
{
	return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) |
	       ((uint32_t)b[2] << 8) | (uint32_t)b[3];
}

static uint64_t ld64be(const uint8_t *b)
{
	return ((uint64_t)ld32be(b) << 32) | (uint64_t)ld32be(b + 4);
}

static void st16be(uint8_t *b, uint16_t v)
{
	b[0] = (uint8_t)(v >> 8);
	b[1] = (uint8_t)v;
}

static void st32be(uint8_t *b, uint32_t v)
{
	b[0] = (uint8_t)(v >> 24);
	b[1] = (uint8_t)(v >> 16);
	b[2] = (uint8_t)(v >> 8);
	b[3] = (uint8_t)v;
}

static void st64be(uint8_t *b, uint64_t v)
{
	st32be(b, (uint32_t)(v >> 32));
	st32be(b + 4, (uint32_t)v);
}

static int has_dup_ccids(const uint8_t *c, unsigned n)
{
	unsigned i, j;

	for (i = 0; i < n; i++) {
		if (c[i] == GMTP_CCID_NONE)
			return 1;
		for (j = i + 1; j < n; j++)
			if (c[i] == c[j])
				return 1;
	}
	return 0;
}

int gmtp_cc_wire_parse_offer(const uint8_t *el, size_t len,
			     struct gmtp_cc_offer *out)
{
	uint8_t n, flags;
	uint32_t nonce;

	if (!el || !out || len < 2)
		return GMTP_EINVAL;
	if (el[0] != GMTP_CC_EL_OFFER)
		return GMTP_EINVAL;
	if (el[1] != (uint8_t)len || len < 8 || len > 8 + GMTP_CC_MAX_PREF)
		return GMTP_EINVAL;
	flags = el[2];
	n = el[3];
	if ((flags & ~0x3u) != 0)
		return GMTP_EINVAL;
	if (n < 1 || n > GMTP_CC_MAX_PREF || (size_t)(8 + n) != len)
		return GMTP_EINVAL;
	nonce = ld32be(el + 4);
	if (nonce == 0)
		return GMTP_EINVAL;
	if (has_dup_ccids(el + 8, n))
		return GMTP_EINVAL;
	gmtp_hal_memset(out, 0, sizeof(*out));
	out->flags = flags;
	out->n = n;
	out->nonce = nonce;
	gmtp_hal_memcpy(out->ccids, el + 8, n);
	return (int)len;
}

int gmtp_cc_wire_parse_select(const uint8_t *el, size_t len,
			      struct gmtp_cc_select *out)
{
	if (!el || !out || len < 2)
		return GMTP_EINVAL;
	if (el[0] != GMTP_CC_EL_SELECT)
		return GMTP_EINVAL;
	if (el[1] != 26 || len < 26)
		return GMTP_EINVAL;
	if ((el[3] & ~0x7u) != 0)
		return GMTP_EINVAL;
	if (ld32be(el + 6) == 0)
		return GMTP_EINVAL;
	if (el[2] == GMTP_CCID_NONE)
		return GMTP_EINVAL;
	gmtp_hal_memset(out, 0, sizeof(*out));
	out->ccid = el[2];
	out->flags = el[3];
	out->fb_interval_ms = ld16be(el + 4);
	out->nonce = ld32be(el + 6);
	gmtp_hal_memcpy(out->selector_id, el + 10, GMTP_CC_SELECTOR_LEN);
	return 26;
}

int gmtp_cc_wire_parse_feedback(const uint8_t *el, size_t len,
				struct gmtp_cc_fb *out)
{
	if (!el || !out || len < 2)
		return GMTP_EINVAL;
	if (el[0] != GMTP_CC_EL_FEEDBACK)
		return GMTP_EINVAL;
	if (el[1] != 48 || len < 48)
		return GMTP_EINVAL;
	if ((el[3] & 0x80u) != 0)
		return GMTP_EINVAL;
	gmtp_hal_memset(out, 0, sizeof(*out));
	out->ccid = el[2];
	out->flags = el[3];
	out->interval_us = ld32be(el + 4);
	out->recv_rate = ld64be(el + 8);
	out->loss_event_rate_ppm = ld32be(el + 16);
	out->recv_pkts = ld32be(el + 20);
	out->lost_pkts = ld32be(el + 24);
	out->ce_pkts = ld32be(el + 28);
	out->qdelay_us = ld32be(el + 32);
	out->owd_trend = (int32_t)ld32be(el + 36);
	out->elapsed_us = ld32be(el + 40);
	out->qdelay_raw_us = ld32be(el + 44);
	return 48;
}

int gmtp_cc_wire_build_offer(const struct gmtp_cc_offer *o,
			     uint8_t *buf, size_t cap)
{
	size_t n;

	if (!o || !buf)
		return GMTP_EINVAL;
	if (o->n < 1 || o->n > GMTP_CC_MAX_PREF || o->nonce == 0)
		return GMTP_EINVAL;
	if ((o->flags & ~0x3u) != 0 || has_dup_ccids(o->ccids, o->n))
		return GMTP_EINVAL;
	n = (size_t)(8 + o->n);
	if (cap < n)
		return GMTP_ENOBUFS;
	buf[0] = GMTP_CC_EL_OFFER;
	buf[1] = (uint8_t)n;
	buf[2] = o->flags;
	buf[3] = o->n;
	st32be(buf + 4, o->nonce);
	gmtp_hal_memcpy(buf + 8, o->ccids, o->n);
	return (int)n;
}

int gmtp_cc_wire_build_select(const struct gmtp_cc_select *s,
			      uint8_t *buf, size_t cap)
{
	if (!s || !buf)
		return GMTP_EINVAL;
	if (s->nonce == 0 || (s->flags & ~0x7u) != 0 || s->ccid == GMTP_CCID_NONE)
		return GMTP_EINVAL;
	if (cap < 26)
		return GMTP_ENOBUFS;
	buf[0] = GMTP_CC_EL_SELECT;
	buf[1] = 26;
	buf[2] = s->ccid;
	buf[3] = s->flags;
	st16be(buf + 4, s->fb_interval_ms);
	st32be(buf + 6, s->nonce);
	gmtp_hal_memcpy(buf + 10, s->selector_id, GMTP_CC_SELECTOR_LEN);
	return 26;
}

int gmtp_cc_wire_build_feedback(const struct gmtp_cc_fb *fb,
				uint8_t *buf, size_t cap)
{
	if (!fb || !buf)
		return GMTP_EINVAL;
	if ((fb->flags & 0x80u) != 0)
		return GMTP_EINVAL;
	if (cap < 48)
		return GMTP_ENOBUFS;
	buf[0] = GMTP_CC_EL_FEEDBACK;
	buf[1] = 48;
	buf[2] = fb->ccid;
	buf[3] = (uint8_t)(fb->flags & 0x7Fu);
	st32be(buf + 4, fb->interval_us);
	st64be(buf + 8, fb->recv_rate);
	st32be(buf + 16, fb->loss_event_rate_ppm);
	st32be(buf + 20, fb->recv_pkts);
	st32be(buf + 24, fb->lost_pkts);
	st32be(buf + 28, fb->ce_pkts);
	st32be(buf + 32, fb->qdelay_us);
	st32be(buf + 36, (uint32_t)fb->owd_trend);
	st32be(buf + 40, fb->elapsed_us);
	st32be(buf + 44, fb->qdelay_raw_us);
	return 48;
}

/* Validate a whole container. At most one of each OFFER, SELECT, FEEDBACK. */
static int walk_ok(const uint8_t *buf, size_t len)
{
	size_t i = 0;
	int n_offer = 0, n_sel = 0, n_fb = 0;

	if (!buf && len)
		return GMTP_EINVAL;
	while (i < len) {
		uint8_t kind, elen;

		kind = buf[i];
		if (kind == GMTP_CC_EL_PAD) {
			i += 1;
			continue;
		}
		if (i + 2 > len)
			return GMTP_EINVAL;
		elen = buf[i + 1];
		if (elen < 2 || i + elen > len)
			return GMTP_EINVAL;
		if (kind == GMTP_CC_EL_OFFER) {
			struct gmtp_cc_offer o;

			if (n_offer++ || gmtp_cc_wire_parse_offer(buf + i, elen, &o) < 0)
				return GMTP_EINVAL;
		} else if (kind == GMTP_CC_EL_SELECT) {
			struct gmtp_cc_select s;

			if (n_sel++ || gmtp_cc_wire_parse_select(buf + i, elen, &s) < 0)
				return GMTP_EINVAL;
		} else if (kind == GMTP_CC_EL_FEEDBACK) {
			struct gmtp_cc_fb fb;

			if (n_fb++ || gmtp_cc_wire_parse_feedback(buf + i, elen, &fb) < 0)
				return GMTP_EINVAL;
		} else {
			/* reserved (4..127) and experimental (128..255): skip */
		}
		i += elen;
	}
	return GMTP_OK;
}

int gmtp_cc_wire_find(const uint8_t *buf, size_t len, uint8_t kind,
		      const uint8_t **el, size_t *el_len)
{
	size_t i = 0;

	if (el)
		*el = 0;
	if (el_len)
		*el_len = 0;
	if (walk_ok(buf, len) != GMTP_OK)
		return GMTP_EINVAL;
	while (i < len) {
		uint8_t k, elen;

		k = buf[i];
		if (k == GMTP_CC_EL_PAD) {
			i += 1;
			continue;
		}
		elen = buf[i + 1];
		if (k == kind) {
			if (el)
				*el = buf + i;
			if (el_len)
				*el_len = elen;
			return (int)elen;
		}
		i += elen;
	}
	return 0;
}

static size_t pad4(size_t n)
{
	return (n + 3u) & ~(size_t)3u;
}

int gmtp_cc_wire_build_cc_var(const uint8_t *elems, size_t elems_len,
			      uint8_t *buf, size_t cap)
{
	size_t padded = pad4(elems_len);
	size_t i;

	if (padded > 0xFFFFu || cap < 4 + padded)
		return GMTP_ENOBUFS;
	if (elems_len && !elems)
		return GMTP_EINVAL;
	buf[0] = GMTP_CC_PKT_VERSION;
	buf[1] = 0;
	st16be(buf + 2, (uint16_t)padded);
	if (elems_len)
		gmtp_hal_memcpy(buf + 4, elems, elems_len);
	for (i = elems_len; i < padded; i++)
		buf[4 + i] = GMTP_CC_EL_PAD;
	return (int)(4 + padded);
}

int gmtp_cc_wire_parse_cc_var(const uint8_t *buf, size_t len,
			      const uint8_t **elems, size_t *elems_len)
{
	uint16_t elen;

	if (elems)
		*elems = 0;
	if (elems_len)
		*elems_len = 0;
	if (!buf || len < 4)
		return GMTP_EINVAL;
	if (buf[0] != GMTP_CC_PKT_VERSION)
		return GMTP_EINVAL;
	if (buf[1] != 0)
		return GMTP_EINVAL;
	elen = ld16be(buf + 2);
	if ((elen & 3u) != 0 || (size_t)(4 + elen) > len)
		return GMTP_EINVAL;
	if (walk_ok(buf + 4, elen) != GMTP_OK)
		return GMTP_EINVAL;
	if (elems)
		*elems = buf + 4;
	if (elems_len)
		*elems_len = elen;
	return (int)(4 + elen);
}

int gmtp_cc_wire_build_ack_ext(const uint8_t *elems, size_t elems_len,
			       uint8_t *buf, size_t cap)
{
	size_t padded = pad4(elems_len);
	size_t ext = 4 + padded;
	size_t i;

	if (ext > 255 || cap < ext)
		return GMTP_ENOBUFS;
	if (elems_len && !elems)
		return GMTP_EINVAL;
	buf[0] = GMTP_CC_EXT_MAGIC;
	buf[1] = (uint8_t)ext;
	buf[2] = GMTP_CC_EXT_VERSION;
	buf[3] = 0;
	if (elems_len)
		gmtp_hal_memcpy(buf + 4, elems, elems_len);
	for (i = elems_len; i < padded; i++)
		buf[4 + i] = GMTP_CC_EL_PAD;
	return (int)ext;
}

int gmtp_cc_wire_parse_ack_ext(const uint8_t *buf, size_t len,
			       const uint8_t **elems, size_t *elems_len)
{
	uint8_t ext;

	if (elems)
		*elems = 0;
	if (elems_len)
		*elems_len = 0;
	if (!buf || len < 4)
		return 0;
	if (buf[0] != GMTP_CC_EXT_MAGIC || buf[2] != GMTP_CC_EXT_VERSION)
		return 0; /* ignore wrong magic or version */
	ext = buf[1];
	if ((ext & 3u) != 0 || ext < 4 || ext > len)
		return 0;
	if (buf[3] != 0)
		return 0;
	if (walk_ok(buf + 4, (size_t)ext - 4) != GMTP_OK)
		return GMTP_EINVAL;
	if (elems)
		*elems = buf + 4;
	if (elems_len)
		*elems_len = (size_t)ext - 4;
	return (int)ext;
}

int gmtp_cc_wire_build_udp_opt(const uint8_t *elems, size_t elems_len,
			       uint8_t *buf, size_t cap)
{
	size_t n = 2 + elems_len; /* Version + Reserved + elements */

	if (n + 2 > 255 || cap < n + 2) /* Type + Length prefix not included? */
		return GMTP_ENOBUFS;
	/* This helper writes the option including Type and Length (4 + elems). */
	if (cap < 2 + 2 + elems_len)
		return GMTP_ENOBUFS;
	if (elems_len && !elems)
		return GMTP_EINVAL;
	buf[0] = GMTP_UDP_OPT_CC;
	buf[1] = (uint8_t)(4 + elems_len);
	buf[2] = GMTP_CC_PKT_VERSION;
	buf[3] = 0;
	if (elems_len)
		gmtp_hal_memcpy(buf + 4, elems, elems_len);
	return (int)(4 + elems_len);
}

int gmtp_cc_wire_parse_udp_opt(const uint8_t *val, size_t val_len,
			       const uint8_t **elems, size_t *elems_len)
{
	/* val is the bytes after Type+Length (Version, Reserved, elements). */
	if (elems)
		*elems = 0;
	if (elems_len)
		*elems_len = 0;
	if (!val || val_len < 2)
		return GMTP_EINVAL;
	if (val[0] != GMTP_CC_PKT_VERSION || val[1] != 0)
		return GMTP_EINVAL;
	if (walk_ok(val + 2, val_len - 2) != GMTP_OK)
		return GMTP_EINVAL;
	if (elems)
		*elems = val + 2;
	if (elems_len)
		*elems_len = val_len - 2;
	return (int)(val_len - 2);
}

void gmtp_cc_expected_id_from_relays(const uint8_t *relays, unsigned nrelays,
				     uint8_t out[GMTP_CC_SELECTOR_LEN])
{
	gmtp_hal_memset(out, 0, GMTP_CC_SELECTOR_LEN);
	if (!relays || nrelays == 0)
		return;
	/* Each entry is 20 octets (id[16] + ipv4[4]); expected id is the
	 * last (nearest upstream) entry's relay_id. */
	gmtp_hal_memcpy(out, relays + (nrelays - 1u) * 20u, GMTP_CC_SELECTOR_LEN);
}
