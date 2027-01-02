/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * gmtp_hal_mock.h - reference mock of the GMTP HAL for unit tests.
 *
 * Hosted C11, single-threaded and deterministic: a virtual clock that only
 * moves when a test advances it, timers fired in expiry order by
 * gmtp_mock_advance_ns(), a malloc-backed allocator with leak accounting
 * and failure injection, a seeded RNG, contiguous packet buffers, one
 * loopback-style transport that captures TX packets and runs on-path
 * hooks, and socket upcalls that count what the core did.
 *
 * The mock enforces the HAL invariants it can observe and counts each
 * breach as a violation, so core tests can assert "zero contract
 * violations". The list is the one in docs/architecture/multi-os.md
 * section 6.14:
 *   context  [sleepable] calls while a HAL lock is held (L2) or in
 *            [atomic] context: timer callbacks, hooks, and the window
 *            between gmtp_mock_enter_atomic() and gmtp_mock_exit_atomic()
 *   T4, T6   cancel_sync from the own callback; double init
 *   W2       work_cancel_sync from the work's own callback
 *   L1       recursive lock, unlock of a lock not held
 *   P3, P4   writes to shared data; push/put overruns (NULL)
 *   P5, H3   CB access, free, tx or deliver of a borrowed packet without
 *            take(); CONSUMED without take(); use of a packet after the
 *            hook returned PASS/PASS_REWRITTEN/DROP
 *   H1       hook_unregister() from a hook
 *   H5       rewrites that the metadata does not allow, or that come
 *            without PASS_REWRITTEN/REPEAT
 *   H6       more than GMTP_HAL_REPEAT_MAX consecutive REPEAT verdicts
 *   tx       TX_F_L2_DST with a bad address length; dir without ref_pkt
 *   S1, S3   nested enter(); upcalls outside enter()/exit(); L3 order
 *   C2       (by construction: the mock's partial sum records parity)
 */
#ifndef GMTP_HAL_MOCK_H
#define GMTP_HAL_MOCK_H

#include "gmtp_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Global state */
void gmtp_mock_reset(void);                 /* forget everything */
void gmtp_mock_seed(uint64_t seed);         /* RNG seed (default fixed) */
void gmtp_mock_set_caps(uint32_t caps);
void gmtp_mock_set_node_id(const uint8_t id[GMTP_HAL_NODE_ID_LEN]);

/* Clock and timers */
uint64_t gmtp_mock_now_ns(void);
/* Move the clock forward (saturating), firing due timers in (expiry, arm
 * order). Callbacks run in [atomic] context. */
void gmtp_mock_advance_ns(uint64_t delta_ns);
unsigned int gmtp_mock_timers_pending(void);

/* Deferred work: run everything queued (FIFO), return how many ran. */
unsigned int gmtp_mock_run_work(void);

/* Execution context: emulate softirq/DISPATCH_LEVEL around core calls. */
void gmtp_mock_enter_atomic(void);
void gmtp_mock_exit_atomic(void);
unsigned int gmtp_mock_atomic_depth(void);

/* Memory */
size_t gmtp_mock_live_allocs(void);         /* blocks not yet freed */
size_t gmtp_mock_live_bytes(void);
/* Make the n-th next allocation (1 = next) fail; 0 disables. */
void gmtp_mock_fail_alloc_nth(unsigned int n);

/* Contract checking */
unsigned int gmtp_mock_violations(void);    /* HAL invariant violations */
const char *gmtp_mock_last_violation(void);
unsigned int gmtp_mock_asserts(void);       /* gmtp_hal_assert_fail calls */
unsigned int gmtp_mock_locks_held(void);

/* Logging */
unsigned int gmtp_mock_log_count(enum gmtp_hal_log_level level);
const char *gmtp_mock_last_log(void);

/*
 * Packets as seen by the "stack" side of a test. After a hook returned
 * PASS or PASS_REWRITTEN the packet belongs to the stack again: the test
 * reads it with gmtp_mock_pkt_data() and frees it with
 * gmtp_mock_stack_free() (HAL calls on it count as H3 violations).
 */
const uint8_t *gmtp_mock_pkt_data(const gmtp_hal_pkt_t *pkt, size_t *len);
void gmtp_mock_stack_free(gmtp_hal_pkt_t *pkt);

/*
 * The mock's gmtp_hal_csum_t: bits 0..31 are a 32-bit one's-complement
 * accumulator of big-endian 16-bit words with end-around carry; bit 32
 * is set when the next byte falls on an odd position (C2). Core code must
 * treat the value as opaque (C1); only HAL tests look inside.
 */
#define GMTP_MOCK_CSUM_ODD ((gmtp_hal_csum_t)1 << 32)

/* Mock transport (kind UDP, all capabilities) */
#define GMTP_MOCK_TX_MAX 64
#define GMTP_MOCK_HOOK_MAX 4

struct gmtp_mock_tx {
	gmtp_hal_pkt_t *pkt;                /* owned by the mock transport */
	struct gmtp_hal_tx_meta meta;       /* ref_pkt cleared (borrowed) */
	bool had_ref_pkt;
};

struct gmtp_mock_tp {
	size_t headroom;                    /* returned by tx_headroom */
	struct gmtp_hal_route route;        /* returned by route_lookup */
	int route_err;                      /* 0 or forced error */
	int tx_err;                         /* 0 or forced error */
	uint32_t caps;                      /* starts as ops->caps; tests may clear bits */
	unsigned int ntx;
	struct gmtp_mock_tx tx[GMTP_MOCK_TX_MAX];
	unsigned int mcast_groups;
	unsigned int nhooks;
	struct {
		uint32_t mask;
		gmtp_hal_hook_fn fn;
		void *arg;
	} hooks[GMTP_MOCK_HOOK_MAX];
	unsigned int hook_calls;
	unsigned int rewrites;              /* PASS_REWRITTEN/REPEAT with a rewrite */
	unsigned int repeats;               /* REPEAT verdicts */
	struct gmtp_hal_hook_out last_rewrite;
};

extern const struct gmtp_hal_transport_ops gmtp_mock_tp_ops;

void gmtp_mock_tp_init(struct gmtp_mock_tp *tp);
void gmtp_mock_tp_clear(struct gmtp_mock_tp *tp); /* free captured pkts */
/*
 * Emulate the stack: run the hooks registered for point, in [atomic]
 * context, with pkt borrowed; the first verdict other than PASS wins.
 * REPEAT calls the same hook again (at most GMTP_HAL_REPEAT_MAX times),
 * with the same hook_meta snapshot; a rewrite without HOOK_REWRITE, or
 * TX_F_L2_DST without L2_REUSE, is a violation.
 * Frees pkt on DROP, as the adapter contract requires. On PASS and
 * PASS_REWRITTEN the packet goes back to the test (see above); for
 * PASS_REWRITTEN the requested rewrite is recorded in tp->last_rewrite.
 */
enum gmtp_hal_verdict gmtp_mock_tp_run_hooks(struct gmtp_mock_tp *tp,
		enum gmtp_hal_hook_point point, gmtp_hal_pkt_t *pkt,
		const struct gmtp_hal_hook_meta *meta);

/* Mock socket */
struct gmtp_mock_sock {
	bool busy;                  /* enter() returns GMTP_EBUSY when set */
	bool entered;
	unsigned int delivered;
	size_t delivered_bytes;
	unsigned int readable, writable, state_changes, errors;
	enum gmtp_hal_sock_state last_state;
	int last_error;
	size_t rcvbuf_limit;        /* 0 = unlimited */
};

extern const struct gmtp_hal_sock_ops gmtp_mock_sock_ops;

#ifdef __cplusplus
}
#endif

#endif /* GMTP_HAL_MOCK_H */
