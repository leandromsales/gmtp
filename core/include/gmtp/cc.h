/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * cc.h - portable CCID congestion-control framework (#138, #47;
 * docs/spec/congestion-control-ccid.md Sections 6-9 and 4.5).
 *
 * The legacy MCC/UCC declarations live in cc_legacy.h and are included
 * below so existing callers keep compiling (ADR-0001, issue #138).
 */
#ifndef GMTP_CC_H
#define GMTP_CC_H

#include "gmtp_hal.h"
#include "gmtp/cc_legacy.h"
#include "gmtp/addr.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GMTP_CC_OPS_VERSION 1
#define GMTP_CCID_LEGACY  0
#define GMTP_CCID_TFRC_SP 1
#define GMTP_CCID_CUBIC   2
#define GMTP_CCID_BBR     3
#define GMTP_CCID_LOWLAT  4
#define GMTP_CCID_EXP_MIN 128
#define GMTP_CCID_EXP_MAX 0xFEu
#define GMTP_CCID_NONE    255
#define GMTP_CC_MAX_REPORTERS 8
#define GMTP_CC_MAX_PREF      8
#define GMTP_CC_MAX_EXTRA     16
#define GMTP_CC_TX_PRIV_MAX   256
#define GMTP_CC_REP_PRIV_MAX  128
#define GMTP_CC_RX_PRIV_MAX   768
#define GMTP_CC_Q_MAX         64
#define GMTP_CC_SELECTOR_LEN  16

enum gmtp_cc_role { GMTP_CC_ROLE_TX = 0, GMTP_CC_ROLE_RX = 1 };
enum gmtp_cc_leg  { GMTP_CC_LEG_UNICAST = 0, GMTP_CC_LEG_MCAST = 1 };

enum gmtp_cc_neg_state {
	GMTP_CC_NEG_IDLE = 0,
	GMTP_CC_NEG_OFFERED,
	GMTP_CC_NEG_SELECTED,
	GMTP_CC_NEG_CONFIRMED,
	GMTP_CC_NEG_FALLBACK,
	GMTP_CC_NEG_REJECTED
};

/* Feedback-sample flags. Bits 0..6 are also the wire flags of Section 8.2.1. */
#define GMTP_CC_FB_NEW_LOSS      (1u << 0)
#define GMTP_CC_FB_APP_LIMITED   (1u << 1)
#define GMTP_CC_FB_ECN_VALID     (1u << 2)
#define GMTP_CC_FB_DELAY_VALID   (1u << 3)
#define GMTP_CC_FB_RMODE         (1u << 4)
#define GMTP_CC_FB_NADA_X        (1u << 5)
#define GMTP_CC_FB_ELAPSED_VALID (1u << 6)
#define GMTP_CC_FB_LEGACY        (1u << 15)

struct gmtp_cc_fb {
	uint64_t recv_rate;
	uint32_t interval_us;
	uint32_t rtt_us;
	uint32_t elapsed_us;
	uint32_t loss_event_rate_ppm;
	uint32_t recv_pkts, lost_pkts, ce_pkts;
	uint32_t qdelay_us;
	uint32_t qdelay_raw_us;
	int32_t  owd_trend;
	uint32_t legacy_rate;
	uint16_t flags;
	uint8_t  ccid;
	uint8_t  reporter;
};

#define GMTP_CC_P_FB_INTERVAL   (1u << 0)
#define GMTP_CC_P_MIN_INTERVAL  (1u << 1)
#define GMTP_CC_P_S_NOMINAL     (1u << 2)
#define GMTP_CC_P_HEADER_H      (1u << 3)
#define GMTP_CC_P_T_MBI         (1u << 4)
#define GMTP_CC_P_CUBIC_C       (1u << 5)
#define GMTP_CC_P_CUBIC_BETA    (1u << 6)
#define GMTP_CC_P_BBR_STARTUP   (1u << 7)
#define GMTP_CC_P_BBR_LOSS      (1u << 8)
#define GMTP_CC_P_BBR_BETA      (1u << 9)
#define GMTP_CC_P_BBR_HEADROOM  (1u << 10)
#define GMTP_CC_P_NADA_XREF     (1u << 11)
#define GMTP_CC_P_NADA_QTH      (1u << 12)
#define GMTP_CC_P_RATE_MIN      (1u << 13)
#define GMTP_CC_P_RATE_MAX      (1u << 14)
#define GMTP_CC_P_ECN           (1u << 15)
#define GMTP_CC_P_UCC_MODE      (1u << 16)
#define GMTP_CC_P_PROBE_RTT     (1u << 17)
#define GMTP_CC_P_FLAGS         (1u << 18)
#define GMTP_CC_P_ALL           ((1u << 19) - 1)

#define GMTP_CC_F_FAST_CONV     (1u << 0)
#define GMTP_CC_F_HYSTART       (1u << 1)
#define GMTP_CC_PREF_STRICT     (1u << 31)

struct gmtp_cc_params {
	uint32_t mask;
	uint32_t flags;
	uint32_t fb_interval_ms;
	uint32_t min_interval_us;
	uint32_t s_nominal;
	uint32_t header_h;
	uint32_t t_mbi_s;
	uint32_t cubic_c_q10;
	uint32_t cubic_beta_q16;
	uint32_t bbr_startup_gain_q16;
	uint32_t bbr_loss_thresh_ppm;
	uint32_t bbr_beta_q16;
	uint32_t bbr_headroom_q16;
	uint32_t nada_xref_us;
	uint32_t nada_qth_us;
	uint32_t reserved0;
	uint64_t rate_min, rate_max;
	uint8_t  ecn;
	uint8_t  ucc_mode;
	uint8_t  probe_rtt;
	uint8_t  reserved[5];
};

GMTP_HAL_STATIC_ASSERT(sizeof(struct gmtp_cc_params) == 88,
		       "gmtp_cc_params must be 88 octets");

struct gmtp_cc_metrics {
	uint64_t allowed_rate, pacing_rate, recv_rate;
	uint32_t srtt_us, min_rtt_us, qdelay_us, loss_ppm;
	uint32_t ce_ppm, n_feedback, n_nofeedback, n_cong_events;
	uint32_t n_floor_excluded;
	uint8_t  ccid, state, limiting_reporter;
	uint8_t  flags;
};

#define GMTP_CC_MET_F_L4S_CLASSIC  (1u << 0)
#define GMTP_CC_MET_F_PROBE_RTT    (1u << 1)
#define GMTP_CC_MET_F_MIN_INTERVAL (1u << 2)

struct gmtp_cc_ops; /* defined below */

struct gmtp_cc_ctx {
	const struct gmtp_cc_ops *ops;
	const struct gmtp_cc_params *params;
	void *priv;
	uint64_t rng;
	uint64_t media_rate, max_tx_rate;
	uint64_t start_rate;
	uint32_t start_srtt_us;
	uint16_t mss;
	uint8_t  leg, role;
	uint8_t  n_reporters;
};

#define GMTP_CC_OPS_F_NEEDS_ECN    (1u << 0)
#define GMTP_CC_OPS_F_NEEDS_OWD    (1u << 1)
#define GMTP_CC_OPS_F_MCAST_OK     (1u << 2)
#define GMTP_CC_OPS_F_EXPERIMENTAL (1u << 3)

struct gmtp_cc_ops {
	uint16_t version;
	uint16_t size;
	uint8_t  ccid;
	uint8_t  flags;
	const char *name;
	uint32_t tx_priv_size;
	uint32_t rep_priv_size;
	uint32_t rx_priv_size;

	int  (*validate_params)(const struct gmtp_cc_params *p,
				uint64_t media_rate, uint64_t max_tx_rate);
	void (*tx_init)(struct gmtp_cc_ctx *c, uint64_t now_ns);
	void (*rep_init)(struct gmtp_cc_ctx *c, unsigned slot, uint64_t now_ns);
	void (*on_feedback)(struct gmtp_cc_ctx *c, const struct gmtp_cc_fb *fb,
			    uint64_t now_ns);
	void (*on_nofeedback)(struct gmtp_cc_ctx *c, uint64_t now_ns);
	void (*on_sent)(struct gmtp_cc_ctx *c, uint32_t bytes, bool app_limited,
			uint64_t now_ns);
	uint64_t (*rep_rate)(const struct gmtp_cc_ctx *c);
	uint64_t (*pacing_rate)(const struct gmtp_cc_ctx *c);
	uint64_t (*next_timer_ns)(const struct gmtp_cc_ctx *c, uint64_t now_ns);
	void (*rx_init)(struct gmtp_cc_ctx *c, uint64_t now_ns);
	void (*on_data)(struct gmtp_cc_ctx *c, uint32_t seq, uint32_t tstamp_ms,
			uint32_t bytes, uint8_t ecn, uint64_t now_ns);
	bool (*fb_due)(const struct gmtp_cc_ctx *c, uint64_t now_ns);
	void (*build_fb)(struct gmtp_cc_ctx *c, struct gmtp_cc_fb *out,
			 uint64_t now_ns);
	uint32_t (*legacy_rate)(const struct gmtp_cc_ctx *c);
	void (*get_metrics)(const struct gmtp_cc_ctx *c,
			    struct gmtp_cc_metrics *m);
};

/* Portable fixed-layout UAPI mirror (Section 7.1.1).
 * Sixteen uint32 fields occupy 64 octets, so the following uint64 fields
 * sit at an 8-octet boundary on i386 and on every 64-bit ABI. */
struct gmtp_cc_params_user {
	uint32_t struct_size;
	uint32_t flags;
	uint32_t mask;
	uint32_t fb_interval_ms;
	uint32_t min_interval_us;
	uint32_t s_nominal;
	uint32_t header_h;
	uint32_t t_mbi_s;
	uint32_t cubic_c_q10;
	uint32_t cubic_beta_q16;
	uint32_t bbr_startup_gain_q16;
	uint32_t bbr_loss_thresh_ppm;
	uint32_t bbr_beta_q16;
	uint32_t bbr_headroom_q16;
	uint32_t nada_xref_us;
	uint32_t nada_qth_us;
	uint64_t rate_min;
	uint64_t rate_max;
	uint8_t  ecn;
	uint8_t  ucc_mode;
	uint8_t  probe_rtt;
	uint8_t  reserved[5];
};

struct gmtp_cc_info {
	uint32_t struct_size;
	uint8_t  ccid;
	uint8_t  ecn;
	uint8_t  state;
	uint8_t  flags;
	uint64_t allowed_rate;
	uint64_t pacing_rate;
	uint64_t recv_rate;
	uint32_t srtt_us;
	uint32_t min_rtt_us;
	uint32_t qdelay_us;
	uint32_t loss_ppm;
	uint32_t ce_ppm;
	uint32_t n_feedback;
	uint32_t n_nofeedback;
	uint32_t n_cong_events;
	uint32_t n_floor_excluded;
	uint8_t  limiting_reporter;
	uint8_t  reserved[3];
};

GMTP_HAL_STATIC_ASSERT(sizeof(struct gmtp_cc_params_user) == 88,
		       "gmtp_cc_params_user must be 88 octets");
GMTP_HAL_STATIC_ASSERT(sizeof(struct gmtp_cc_info) == 72,
		       "gmtp_cc_info must be 72 octets");
GMTP_HAL_STATIC_ASSERT(GMTP_HAL_OFFSETOF(struct gmtp_cc_params_user, rate_min) == 64,
		       "rate_min offset");
GMTP_HAL_STATIC_ASSERT(GMTP_HAL_OFFSETOF(struct gmtp_cc_params_user, ecn) == 80,
		       "ecn offset");
GMTP_HAL_STATIC_ASSERT(GMTP_HAL_OFFSETOF(struct gmtp_cc_info, allowed_rate) == 8,
		       "allowed_rate offset");

/* Q16 constants of Section 4.5 (rounded to nearest). */
#define GMTP_CC_Q16_1          65536u
#define GMTP_CC_Q16_BETA       45875u  /* 0.7 */
#define GMTP_CC_Q16_ALPHA_C    34696u  /* CUBIC Reno-friendly alpha */
#define GMTP_CC_Q16_085        55706u  /* 0.85 */
#define GMTP_CC_Q16_15         98304u  /* 1.5 */
#define GMTP_CC_Q16_277        181535u /* 2.77 */
#define GMTP_CC_Q16_05         32768u  /* 0.5 */
#define GMTP_CC_Q16_090        58982u  /* 0.90 */
#define GMTP_CC_Q16_125        81920u  /* 1.25 */
#define GMTP_CC_Q16_099        64881u  /* 0.99 */
#define GMTP_CC_Q16_105        68813u  /* 1.05 */
#define GMTP_CC_Q16_G          4096u   /* 1/16 */
#define GMTP_CC_CUBIC_C_Q10    410u

/* ---- math helpers (Section 4.5) ---- */
uint64_t gmtp_cc_mul_q16(uint64_t x, uint32_t g);
uint64_t gmtp_cc_div64(uint64_t a, uint64_t b);
uint64_t gmtp_cc_muldiv64(uint64_t a, uint32_t b, uint32_t c);
int64_t  gmtp_cc_smuldiv64(int64_t a, uint32_t b, uint32_t c);
uint32_t gmtp_cc_isqrt64(uint64_t x);
uint32_t gmtp_cc_icbrt64(uint64_t x);
uint64_t gmtp_cc_ewma_q16(uint64_t avg, uint64_t sample, uint32_t g);
uint32_t gmtp_cc_exp_neg_q16(uint32_t x_q16);
uint32_t gmtp_cc_rand32(struct gmtp_cc_ctx *c);

struct gmtp_cc_minmax_sample {
	uint64_t t;
	uint64_t v;
};

struct gmtp_cc_minmax {
	struct gmtp_cc_minmax_sample s[3];
};

void gmtp_cc_minmax_reset(struct gmtp_cc_minmax *m, uint64_t t, uint64_t v);
uint64_t gmtp_cc_minmax_running_min(struct gmtp_cc_minmax *m, uint64_t win,
				    uint64_t t, uint64_t v);
uint64_t gmtp_cc_minmax_running_max(struct gmtp_cc_minmax *m, uint64_t win,
				    uint64_t t, uint64_t v);
uint64_t gmtp_cc_minmax_get(const struct gmtp_cc_minmax *m);

/* ---- wire elements (Section 8.2) ---- */
#define GMTP_CC_EL_PAD      0
#define GMTP_CC_EL_OFFER    1
#define GMTP_CC_EL_SELECT   2
#define GMTP_CC_EL_FEEDBACK 3

#define GMTP_CC_OFFER_F_ECN  (1u << 0)
#define GMTP_CC_OFFER_F_L4S  (1u << 1)
#define GMTP_CC_SEL_F_ECN    (1u << 0)
#define GMTP_CC_SEL_F_L4S    (1u << 1)
#define GMTP_CC_SEL_F_REJECT (1u << 2)

#define GMTP_CC_PKT_VERSION  1
#define GMTP_CC_EXT_MAGIC    0xC7u
#define GMTP_CC_EXT_VERSION  1
#define GMTP_UDP_OPT_CC      0x85u

struct gmtp_cc_offer {
	uint8_t  flags;
	uint8_t  n;
	uint32_t nonce;
	uint8_t  ccids[GMTP_CC_MAX_PREF];
};

struct gmtp_cc_select {
	uint8_t  ccid;
	uint8_t  flags;
	uint16_t fb_interval_ms;
	uint32_t nonce;
	uint8_t  selector_id[GMTP_CC_SELECTOR_LEN];
};

/* Negative: container ignored (malformed). 0: no such element. >0: length. */
int gmtp_cc_wire_parse_offer(const uint8_t *el, size_t len,
			     struct gmtp_cc_offer *out);
int gmtp_cc_wire_parse_select(const uint8_t *el, size_t len,
			      struct gmtp_cc_select *out);
int gmtp_cc_wire_parse_feedback(const uint8_t *el, size_t len,
				struct gmtp_cc_fb *out);
int gmtp_cc_wire_build_offer(const struct gmtp_cc_offer *o,
			     uint8_t *buf, size_t cap);
int gmtp_cc_wire_build_select(const struct gmtp_cc_select *s,
			      uint8_t *buf, size_t cap);
int gmtp_cc_wire_build_feedback(const struct gmtp_cc_fb *fb,
				uint8_t *buf, size_t cap);

/* Walk a container of elements. Returns GMTP_OK or GMTP_EINVAL (malformed). */
int gmtp_cc_wire_find(const uint8_t *buf, size_t len, uint8_t kind,
		      const uint8_t **el, size_t *el_len);

/* Native CC packet variable part (4 octets) plus padded elements. */
int gmtp_cc_wire_build_cc_var(const uint8_t *elems, size_t elems_len,
			      uint8_t *buf, size_t cap);
int gmtp_cc_wire_parse_cc_var(const uint8_t *buf, size_t len,
			      const uint8_t **elems, size_t *elems_len);

/* ACK/FEEDBACK extension (magic 0xC7). Returns 0 if absent/ignored. */
int gmtp_cc_wire_parse_ack_ext(const uint8_t *buf, size_t len,
			       const uint8_t **elems, size_t *elems_len);
int gmtp_cc_wire_build_ack_ext(const uint8_t *elems, size_t elems_len,
			       uint8_t *buf, size_t cap);

/* GMTP-UDP option 0x85 value (Version, Reserved, elements). */
int gmtp_cc_wire_parse_udp_opt(const uint8_t *val, size_t val_len,
			       const uint8_t **elems, size_t *elems_len);
int gmtp_cc_wire_build_udp_opt(const uint8_t *elems, size_t elems_len,
			       uint8_t *buf, size_t cap);

/* Expected selector id of a REGISTER_REPLY relay list (last entry, or zeros). */
void gmtp_cc_expected_id_from_relays(const uint8_t *relays, unsigned nrelays,
				     uint8_t out[GMTP_CC_SELECTOR_LEN]);

/* ---- registry (Section 6.4) ---- */
struct gmtp_core;

int gmtp_cc_register(struct gmtp_core *core, const struct gmtp_cc_ops *ops);
int gmtp_cc_unregister(struct gmtp_core *core, uint8_t ccid);
const struct gmtp_cc_ops *gmtp_cc_find(const struct gmtp_core *core, uint8_t ccid);
bool gmtp_cc_allowed(const struct gmtp_core *core, uint8_t ccid);
int  gmtp_cc_set_allowed(struct gmtp_core *core, const uint8_t *ccids, unsigned n);
int  gmtp_cc_set_default(struct gmtp_core *core, uint8_t ccid);
void gmtp_cc_registry_init(struct gmtp_core *core);

extern const struct gmtp_cc_ops gmtp_ccid0_ops;
void gmtp_ccid0_rx_sample(struct gmtp_cc_ctx *c, uint32_t rtt_us, uint32_t p_ppm);

extern const struct gmtp_cc_ops gmtp_ccid1_ops;
/* Direct fixed-point TFRC equation of Section 5.2.2 item 1 (p in ppm). */
uint32_t gmtp_ccid1_f_q20(uint32_t p_ppm);
uint64_t gmtp_ccid1_calc_x(uint16_t s, uint32_t rtt_us, uint32_t p_ppm);
uint64_t gmtp_ccid1_calc_x_sp(uint16_t s_nom, uint32_t rtt_us, uint32_t p_ppm,
			      uint32_t s_true, uint32_t h);
uint32_t gmtp_ccid1_invert_rate(uint16_t s, uint32_t rtt_us, uint64_t x);

extern const struct gmtp_cc_ops gmtp_ccid2_ops;
/* CUBIC growth helpers (Section 5.3.2); used by unit tests. */
uint64_t gmtp_ccid2_k_tu(uint64_t w_max_q10, uint64_t w_q10, uint32_t c_q10);
uint64_t gmtp_ccid2_w_cubic_q10(uint64_t w_max_q10, int64_t t_minus_k_tu,
				uint32_t c_q10);
uint64_t gmtp_ccid2_window_q10(const struct gmtp_cc_ctx *c);
uint64_t gmtp_ccid2_w_max_q10(const struct gmtp_cc_ctx *c);
uint64_t gmtp_ccid2_w_est_q10(const struct gmtp_cc_ctx *c);
uint64_t gmtp_ccid2_k_tu_state(const struct gmtp_cc_ctx *c);

/* CCID-3 (bbr) state machine identifiers (Section 5.4.2). */
#define GMTP_CCID3_ST_STARTUP         1u
#define GMTP_CCID3_ST_DRAIN           2u
#define GMTP_CCID3_ST_PROBEBW_DOWN    3u
#define GMTP_CCID3_ST_PROBEBW_CRUISE  4u
#define GMTP_CCID3_ST_PROBEBW_REFILL  5u
#define GMTP_CCID3_ST_PROBEBW_UP      6u
#define GMTP_CCID3_ST_PROBERTT        7u

extern const struct gmtp_cc_ops gmtp_ccid3_ops;
uint8_t  gmtp_ccid3_state(const struct gmtp_cc_ctx *c);
uint64_t gmtp_ccid3_max_bw(const struct gmtp_cc_ctx *c);
uint32_t gmtp_ccid3_min_rtt_us(const struct gmtp_cc_ctx *c);
uint32_t gmtp_ccid3_pacing_gain_q16(const struct gmtp_cc_ctx *c);
uint64_t gmtp_ccid3_bound_rate(const struct gmtp_cc_ctx *c);

extern const struct gmtp_cc_ops gmtp_ccid4_ops;
uint64_t gmtp_ccid4_r_ref(const struct gmtp_cc_ctx *c);
uint64_t gmtp_ccid4_a_s(const struct gmtp_cc_ctx *c);
uint32_t gmtp_ccid4_alpha_q16(const struct gmtp_cc_ctx *c);
uint8_t  gmtp_ccid4_classic_detected(const struct gmtp_cc_ctx *c);
uint8_t  gmtp_ccid4_rmode(const struct gmtp_cc_ctx *c);
uint32_t gmtp_ccid4_x_curr(const struct gmtp_cc_ctx *c);
uint32_t gmtp_ccid4_qdelay_us(const struct gmtp_cc_ctx *c);

/* ---- per-leg state (Section 6.5, 8, 9) ---- */
struct gmtp_cc_reporter_slot {
	struct gmtp_hal_addr addr;
	uint8_t used;
	uint8_t confirmed;
	uint8_t excluded;
	uint8_t offered;
	uint8_t nclients;
	uint64_t elected_ns;
	uint64_t last_fb_ns;
	uint64_t below_since_ns;
	uint64_t above_since_ns;
	struct gmtp_cc_fb last;
};

struct gmtp_cc_qent {
	uint32_t bytes;
	uint32_t seq;
};

enum gmtp_cc_event_reason {
	GMTP_CC_EV_IGNORED_SELECT = 0,
	GMTP_CC_EV_FAILED_CONFIRM,
	GMTP_CC_EV_MALFORMED,
	GMTP_CC_EV_QUEUE_DROP,
	GMTP_CC_EV_N
};

struct gmtp_cc_leg_state {
	struct gmtp_core *core;
	struct gmtp_cc_ctx ctx;
	struct gmtp_cc_params params;
	const struct gmtp_cc_ops *ops_active;
	const struct gmtp_cc_ops *ops_selected;
	uint8_t selected_ccid;
	uint8_t neg_state;
	uint8_t strict;
	uint8_t has_ecn_cap;
	uint8_t pref[GMTP_CC_MAX_PREF];
	uint8_t n_pref;
	uint32_t offer_nonce;
	uint8_t offer_retries;
	uint8_t acks_without_elem;
	uint8_t udp_final;
	uint8_t self_id[GMTP_CC_SELECTOR_LEN];
	uint8_t expected_id[GMTP_CC_SELECTOR_LEN];
	uint64_t offer_last_ns;
	struct gmtp_cc_reporter_slot slots[GMTP_CC_MAX_REPORTERS];
	uint8_t n_slots;
	/* uint64-aligned: CCIDs overlay uint64 state on these buffers. */
	union {
		uint64_t tx_priv_align;
		uint8_t tx_priv[GMTP_CC_TX_PRIV_MAX];
	};
	union {
		uint64_t rep_priv_align;
		uint8_t rep_priv[GMTP_CC_MAX_REPORTERS * GMTP_CC_REP_PRIV_MAX];
	};
	union {
		uint64_t rx_priv_align;
		uint8_t rx_priv[GMTP_CC_RX_PRIV_MAX];
	};
	struct gmtp_cc_qent q[GMTP_CC_Q_MAX];
	unsigned q_head, q_n;
	uint64_t q_bytes;
	uint32_t q_drops;
	struct gmtp_cc_metrics metrics;
	uint32_t events[GMTP_CC_EV_N];
	/* CCID-0 private (multicast mean). */
	uint32_t cc0_sum;
	uint32_t cc0_n;
	uint32_t cc0_last_rate;
	uint32_t cc0_rx_rate;
};

void gmtp_cc_params_init(struct gmtp_cc_params *p);
int  gmtp_cc_params_from_user(struct gmtp_cc_params *p,
			      const struct gmtp_cc_params_user *u);
void gmtp_cc_params_to_user(const struct gmtp_cc_params *p,
			    struct gmtp_cc_params_user *u);
int  gmtp_cc_pref_prepare(uint8_t *pref, uint8_t *n, int strict);

int  gmtp_cc_leg_init(struct gmtp_cc_leg_state *l, struct gmtp_core *core,
		      uint8_t ccid, const struct gmtp_cc_params *p,
		      uint8_t leg, uint8_t role, uint64_t now_ns);
void gmtp_cc_leg_destroy(struct gmtp_cc_leg_state *l);
void gmtp_cc_leg_set_ids(struct gmtp_cc_leg_state *l,
			 const uint8_t self_id[GMTP_CC_SELECTOR_LEN],
			 const uint8_t expected_id[GMTP_CC_SELECTOR_LEN]);
void gmtp_cc_leg_set_pref(struct gmtp_cc_leg_state *l,
			  const uint8_t *pref, uint8_t n, int strict);
void gmtp_cc_leg_set_rates(struct gmtp_cc_leg_state *l,
			   uint64_t media_rate, uint64_t max_tx_rate,
			   uint64_t start_rate, uint32_t start_srtt_us);
void gmtp_cc_leg_set_ecn_cap(struct gmtp_cc_leg_state *l, int has_cap);
void gmtp_cc_leg_feedback(struct gmtp_cc_leg_state *l, const struct gmtp_cc_fb *fb,
			  uint64_t now_ns);
void gmtp_cc_leg_sent(struct gmtp_cc_leg_state *l, uint32_t bytes, bool app_limited,
		      uint64_t now_ns);
void gmtp_cc_leg_data(struct gmtp_cc_leg_state *l, uint32_t seq, uint32_t tstamp_ms,
		      uint32_t bytes, uint8_t ecn, uint64_t now_ns);
void gmtp_cc_leg_timer(struct gmtp_cc_leg_state *l, uint64_t now_ns);
bool gmtp_cc_leg_fb_due(const struct gmtp_cc_leg_state *l, uint64_t now_ns);
int  gmtp_cc_leg_build_fb(struct gmtp_cc_leg_state *l, struct gmtp_cc_fb *out,
			  uint64_t now_ns);
uint64_t gmtp_cc_leg_next_timer_ns(const struct gmtp_cc_leg_state *l,
				   uint64_t now_ns);
uint64_t gmtp_cc_leg_rate(const struct gmtp_cc_leg_state *l);
uint64_t gmtp_cc_leg_pacing(const struct gmtp_cc_leg_state *l);
uint32_t gmtp_cc_leg_transm_r(const struct gmtp_cc_leg_state *l);
int  gmtp_cc_leg_reporter_add(struct gmtp_cc_leg_state *l, const struct gmtp_hal_addr *a,
			      bool offered, uint8_t nclients);
void gmtp_cc_leg_reporter_del(struct gmtp_cc_leg_state *l, unsigned slot);
int  gmtp_cc_leg_build_offer(struct gmtp_cc_leg_state *l, uint8_t *buf, size_t len);
int  gmtp_cc_leg_on_offer(struct gmtp_cc_leg_state *l, const uint8_t *el, size_t len,
			  const uint8_t self_id[16], uint8_t *sel, size_t sel_len);
int  gmtp_cc_leg_on_select(struct gmtp_cc_leg_state *l, const uint8_t *el, size_t len,
			   const uint8_t expected_id[16]);
/* Confirmation path: inspect an ACK/FEEDBACK (element optional). */
void gmtp_cc_leg_on_ack_feedback(struct gmtp_cc_leg_state *l,
				 const struct gmtp_cc_fb *elem_or_null,
				 uint32_t transm_r, uint64_t now_ns);
/* UDP: first REQUESTNOTIFY / REGISTER_REPLY without SELECT is final. */
void gmtp_cc_leg_udp_no_select(struct gmtp_cc_leg_state *l);
void gmtp_cc_leg_get_metrics(const struct gmtp_cc_leg_state *l,
			     struct gmtp_cc_metrics *m);
void gmtp_cc_leg_get_info(const struct gmtp_cc_leg_state *l,
			  struct gmtp_cc_info *info);

/* Under-rate queue (Section 9.4). Returns bytes dropped from the head. */
uint32_t gmtp_cc_leg_queue_enqueue(struct gmtp_cc_leg_state *l,
				   uint32_t seq, uint32_t bytes);
uint32_t gmtp_cc_leg_queue_cap(const struct gmtp_cc_leg_state *l);

/* Floor used by CCIDs 1-4: rate_min, or media_rate/4. 0 if still unset. */
uint64_t gmtp_cc_leg_floor(const struct gmtp_cc_leg_state *l);

#ifdef __cplusplus
}
#endif

#endif /* GMTP_CC_H */
