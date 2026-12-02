/* SPDX-License-Identifier: GPL-2.0-only */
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
 * The mock also enforces the HAL invariants it can observe (L2: no
 * [sleepable] call while a HAL lock is held; T4; P3; P4; S1/S3) and
 * counts violations, so core tests can assert "zero contract violations".
 * See docs/architecture/multi-os.md section 6.9.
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
/* Move the clock forward, firing due timers in (expiry, arm order). */
void gmtp_mock_advance_ns(uint64_t delta_ns);
unsigned int gmtp_mock_timers_pending(void);

/* Deferred work: run everything queued (FIFO), return how many ran. */
unsigned int gmtp_mock_run_work(void);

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

/* Mock transport (kind UDP, all capabilities) */
#define GMTP_MOCK_TX_MAX 64
#define GMTP_MOCK_HOOK_MAX 4

struct gmtp_mock_tx {
	gmtp_hal_pkt_t *pkt;                /* owned by the mock transport */
	struct gmtp_hal_tx_meta meta;
};

struct gmtp_mock_tp {
	size_t headroom;                    /* returned by tx_headroom */
	struct gmtp_hal_route route;        /* returned by route_lookup */
	int route_err;                      /* 0 or forced error */
	int tx_err;                         /* 0 or forced error */
	unsigned int ntx;
	struct gmtp_mock_tx tx[GMTP_MOCK_TX_MAX];
	unsigned int mcast_groups;
	unsigned int nhooks;
	struct {
		uint32_t mask;
		gmtp_hal_hook_fn fn;
		void *arg;
	} hooks[GMTP_MOCK_HOOK_MAX];
};

extern const struct gmtp_hal_transport_ops gmtp_mock_tp_ops;

void gmtp_mock_tp_init(struct gmtp_mock_tp *tp);
void gmtp_mock_tp_clear(struct gmtp_mock_tp *tp); /* free captured pkts */
/* Emulate the stack: run registered hooks for point; first non-PASS wins.
 * Frees pkt on DROP, as the adapter contract requires. */
enum gmtp_hal_verdict gmtp_mock_tp_run_hooks(struct gmtp_mock_tp *tp,
		enum gmtp_hal_hook_point point, gmtp_hal_pkt_t *pkt,
		const struct gmtp_hal_rx_meta *meta);

/* Mock socket */
struct gmtp_mock_sock {
	bool busy;                  /* enter() returns GMTP_EBUSY when set */
	bool entered;
	unsigned int delivered;
	size_t delivered_bytes;
	unsigned int readable, writable, state_changes, errors;
	int last_state;
	int last_error;
	size_t rcvbuf_limit;        /* 0 = unlimited */
};

extern const struct gmtp_hal_sock_ops gmtp_mock_sock_ops;

#ifdef __cplusplus
}
#endif

#endif /* GMTP_HAL_MOCK_H */
