// SPDX-License-Identifier: GPL-2.0-only
/*
 * test_hal_mock.c - executable reading of the HAL contract
 * (docs/architecture/multi-os.md section 6) against the reference mock.
 *
 * Plain C11 with no test framework so it runs anywhere; issue #67 moves
 * it under the chosen framework (Unity or CMocka).
 */
#include "gmtp_hal_mock.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

#define MS(x) ((uint64_t)(x) * 1000000u)

/* ---------------------------------------------------------------- */
static void test_version_clock_math(void)
{
	gmtp_mock_reset();
	CHECK((gmtp_hal_version() >> 16) == GMTP_HAL_VERSION_MAJOR);
	CHECK(gmtp_hal_now_ns() == 0);
	gmtp_mock_advance_ns(MS(1500));
	CHECK(gmtp_hal_now_ms32() == 1500);
	CHECK(gmtp_hal_div64_u64(10000000000ull, 3) == 3333333333ull);
	CHECK(gmtp_mock_violations() == 0);
	(void)gmtp_hal_div64_u64(1, 0);
	CHECK(gmtp_mock_violations() == 1);
}

/* ---------------------------------------------------------------- */
static unsigned int order[8], norder;
static uint64_t fired_at[8];

static void record_cb(gmtp_hal_timer_t *t, void *arg)
{
	(void)t;
	fired_at[norder] = gmtp_hal_now_ns();
	order[norder++] = (unsigned int)(uintptr_t)arg;
}

static unsigned int periodic_runs;

static void periodic_cb(gmtp_hal_timer_t *t, void *arg)
{
	(void)arg;
	if (++periodic_runs < 5)
		gmtp_hal_timer_arm(t, MS(10)); /* periodic = re-arm (ADR 6.4) */
}

static void self_cancel_cb(gmtp_hal_timer_t *t, void *arg)
{
	(void)arg;
	gmtp_hal_timer_cancel_sync(t); /* T4 violation on purpose */
}

static void test_timers(void)
{
	gmtp_hal_timer_t a, b, c, p, s;

	gmtp_mock_reset();
	norder = 0;
	CHECK(gmtp_hal_timer_init(&a, record_cb, (void *)1) == 0);
	CHECK(gmtp_hal_timer_init(&b, record_cb, (void *)2) == 0);
	CHECK(gmtp_hal_timer_init(&c, record_cb, (void *)3) == 0);
	gmtp_hal_timer_arm(&a, MS(30));
	gmtp_hal_timer_arm(&b, MS(10));
	gmtp_hal_timer_arm(&c, MS(20));
	gmtp_hal_timer_arm(&a, MS(5));          /* T3: moves the expiry */
	CHECK(gmtp_mock_timers_pending() == 3);
	CHECK(gmtp_hal_timer_cancel(&c) == true);
	CHECK(gmtp_hal_timer_cancel(&c) == false);
	gmtp_mock_advance_ns(MS(100));
	CHECK(norder == 2 && order[0] == 1 && order[1] == 2);
	CHECK(fired_at[0] == MS(5) && fired_at[1] == MS(10)); /* T5 */
	CHECK(!gmtp_hal_timer_pending(&a));

	CHECK(gmtp_hal_timer_init(&p, periodic_cb, NULL) == 0);
	gmtp_hal_timer_arm(&p, MS(10));
	gmtp_mock_advance_ns(MS(1000));
	CHECK(periodic_runs == 5);

	CHECK(gmtp_hal_timer_init(&s, self_cancel_cb, NULL) == 0);
	gmtp_hal_timer_arm(&s, 1);
	gmtp_mock_advance_ns(1);
	CHECK(gmtp_mock_violations() == 1);
	CHECK(strstr(gmtp_mock_last_violation(), "T4") != NULL);

	gmtp_hal_timer_destroy(&a);
	gmtp_hal_timer_destroy(&b);
	gmtp_hal_timer_destroy(&c);
	gmtp_hal_timer_destroy(&p);
	gmtp_hal_timer_destroy(&s);
	CHECK(gmtp_mock_timers_pending() == 0);
}

/* ---------------------------------------------------------------- */
static void test_memory(void)
{
	uint8_t *z;
	gmtp_hal_cache_t *cache;
	void *o;

	gmtp_mock_reset();
	z = gmtp_hal_alloc(64, GMTP_HAL_ALLOC_ZERO);
	CHECK(z != NULL);
	for (unsigned int i = 0; z && i < 64; i++)
		CHECK(z[i] == 0);
	CHECK(gmtp_mock_live_allocs() == 1 && gmtp_mock_live_bytes() == 64);
	gmtp_hal_free(z);
	gmtp_hal_free(NULL);
	CHECK(gmtp_mock_live_allocs() == 0);

	gmtp_mock_fail_alloc_nth(2);
	z = gmtp_hal_alloc(8, 0);
	CHECK(z != NULL);
	CHECK(gmtp_hal_alloc(8, 0) == NULL);      /* injected failure */
	gmtp_hal_free(z);

	cache = gmtp_hal_cache_create("mcc_rxh_cache", 24);
	CHECK(cache != NULL);
	o = gmtp_hal_cache_alloc(cache, 0);
	CHECK(o != NULL);
	gmtp_hal_cache_free(cache, o);
	gmtp_hal_cache_destroy(cache);
	CHECK(gmtp_mock_live_allocs() == 0);
	CHECK(gmtp_mock_violations() == 0);
}

/* ---------------------------------------------------------------- */
static void test_locks_atomics(void)
{
	gmtp_hal_lock_t l;
	gmtp_hal_atomic32_t a = { 0 };
	void *p;

	gmtp_mock_reset();
	CHECK(gmtp_hal_lock_init(&l) == 0);
	gmtp_hal_lock(&l);
	CHECK(gmtp_mock_locks_held() == 1);
	p = gmtp_hal_alloc(4, 0);                 /* atomic alloc: allowed */
	CHECK(gmtp_mock_violations() == 0);
	gmtp_hal_free(p);
	p = gmtp_hal_alloc(4, GMTP_HAL_ALLOC_MAY_SLEEP); /* L2 violation */
	CHECK(gmtp_mock_violations() == 1);
	gmtp_hal_free(p);
	gmtp_hal_lock(&l);                        /* recursive: L1 */
	CHECK(gmtp_mock_violations() == 2);
	gmtp_hal_unlock(&l);
	CHECK(gmtp_mock_locks_held() == 0);
	gmtp_hal_lock_destroy(&l);

	CHECK(gmtp_hal_atomic32_add(&a, 5) == 5);
	CHECK(gmtp_hal_atomic32_add(&a, (uint32_t)-1) == 4);
	CHECK(gmtp_hal_atomic32_cas(&a, 4, 9));
	CHECK(!gmtp_hal_atomic32_cas(&a, 4, 1));
	CHECK(gmtp_hal_atomic32_load(&a) == 9);
}

/* ---------------------------------------------------------------- */
static unsigned int work_runs;

static void work_fn(gmtp_hal_work_t *w, void *arg)
{
	(void)w;
	(void)arg;
	work_runs++;
}

static void test_work_rng_identity(void)
{
	gmtp_hal_work_t w;
	uint8_t r1[20], r2[20], id[GMTP_HAL_NODE_ID_LEN];

	gmtp_mock_reset();
	work_runs = 0;
	CHECK(gmtp_hal_work_init(&w, work_fn, NULL) == 0);
	CHECK(gmtp_hal_work_queue(&w) == true);
	CHECK(gmtp_hal_work_queue(&w) == false);  /* already queued */
	CHECK(gmtp_mock_run_work() == 1 && work_runs == 1);
	gmtp_hal_work_destroy(&w);

	gmtp_mock_seed(42);
	gmtp_hal_random_bytes(r1, sizeof(r1));
	gmtp_mock_seed(42);
	gmtp_hal_random_bytes(r2, sizeof(r2));
	CHECK(memcmp(r1, r2, sizeof(r1)) == 0);   /* deterministic tests */

	CHECK(gmtp_hal_node_id(id) == 0);
	CHECK(id[0] == 0 && id[15] == 15);
}

/* ---------------------------------------------------------------- */
static void test_packets(void)
{
	/* RFC 1071 section 3 example: 00 01 f2 03 f4 f5 f6 f7 -> 2ddf0 */
	static const uint8_t v[8] = { 0x00, 0x01, 0xf2, 0x03,
				      0xf4, 0xf5, 0xf6, 0xf7 };
	gmtp_hal_pkt_t *pkt, *cl, *cp;
	uint8_t *h, out[8];
	uint32_t s;

	gmtp_mock_reset();
	pkt = gmtp_hal_pkt_alloc(36, 8, 0);
	CHECK(pkt != NULL);
	if (!pkt)
		return;
	CHECK(gmtp_hal_pkt_len(pkt) == 8 && gmtp_hal_pkt_headroom(pkt) == 36);
	CHECK(gmtp_hal_pkt_copy_in(pkt, 0, v, 8) == 0);
	s = gmtp_hal_pkt_csum(pkt, 0, 8, 0);
	s = (s & 0xffffu) + (s >> 16);
	CHECK(s == 0xddf2u);                      /* folded RFC 1071 value */

	h = gmtp_hal_pkt_push(pkt, 36);           /* 36-byte fixed header */
	CHECK(h != NULL && gmtp_hal_pkt_len(pkt) == 44);
	CHECK(gmtp_hal_pkt_push(pkt, 1) == NULL); /* P4: no headroom left */
	CHECK(gmtp_hal_pkt_put(pkt, 1) == NULL);  /* P4: no tailroom */
	CHECK(gmtp_hal_pkt_contig(pkt, 36) != NULL);
	CHECK(gmtp_hal_pkt_contig(pkt, 45) == NULL);
	CHECK(gmtp_hal_pkt_pull(pkt, 36) != NULL);
	CHECK(gmtp_hal_pkt_copy_out(pkt, 0, out, 8) == 0);
	CHECK(memcmp(out, v, 8) == 0);
	CHECK(gmtp_hal_pkt_copy_out(pkt, 4, out, 8) == GMTP_EINVAL);
	CHECK(gmtp_hal_pkt_trim(pkt, 4) == 0 && gmtp_hal_pkt_len(pkt) == 4);
	memset(gmtp_hal_pkt_cb(pkt), 0x11, GMTP_HAL_PKT_CB_SIZE);

	cl = gmtp_hal_pkt_clone(pkt, 0);
	CHECK(cl != NULL);
	CHECK(gmtp_hal_pkt_copy_in(cl, 0, v, 1) == GMTP_EINVAL); /* P3 */
	CHECK(gmtp_mock_violations() == 1);
	cp = gmtp_hal_pkt_copy(cl, 0);
	CHECK(cp != NULL);
	CHECK(gmtp_hal_pkt_copy_in(cp, 0, v, 1) == 0); /* private copy */
	CHECK(((uint8_t *)gmtp_hal_pkt_cb(cp))[0] == 0x11);
	gmtp_hal_pkt_free(cl);
	gmtp_hal_pkt_free(cp);
	gmtp_hal_pkt_free(pkt);
	CHECK(gmtp_mock_live_allocs() == 0);
}

/* ---------------------------------------------------------------- */
static enum gmtp_hal_verdict steal_hook(void *arg,
		enum gmtp_hal_hook_point point, gmtp_hal_pkt_t *pkt,
		const struct gmtp_hal_rx_meta *meta)
{
	(void)point;
	(void)meta;
	*(gmtp_hal_pkt_t **)arg = pkt;            /* core now owns it */
	return GMTP_HAL_CONSUMED;
}

static void test_transport(void)
{
	struct gmtp_mock_tp tp;
	const struct gmtp_hal_transport_ops *ops = &gmtp_mock_tp_ops;
	struct gmtp_hal_tx_meta tx = { .dir = GMTP_HAL_TX_DIR_ROUTE };
	struct gmtp_hal_rx_meta rx = { .ip_proto = 17 };
	struct gmtp_hal_route rt;
	struct gmtp_hal_addr group = { .family = GMTP_HAL_AF_INET4 };
	gmtp_hal_pkt_t *pkt, *stolen = NULL;

	gmtp_mock_reset();
	gmtp_mock_tp_init(&tp);
	CHECK(ops->size == sizeof(*ops) && ops->kind == GMTP_HAL_TP_UDP);
	CHECK(ops->route_lookup(&tp, &group, &rt) == 0 && rt.mtu == 1500);

	pkt = gmtp_hal_pkt_alloc(ops->tx_headroom(&tp), 36, 0);
	CHECK(pkt != NULL);
	CHECK(ops->tx(&tp, pkt, &tx) == 0 && tp.ntx == 1);
	tp.tx_err = GMTP_EHOSTUNREACH;
	pkt = gmtp_hal_pkt_alloc(ops->tx_headroom(&tp), 36, 0);
	CHECK(ops->tx(&tp, pkt, &tx) == GMTP_EHOSTUNREACH); /* consumed */
	gmtp_mock_tp_clear(&tp);
	CHECK(gmtp_mock_live_allocs() == 0);

	CHECK(ops->mcast_join(&tp, &group, 1) == 0 && tp.mcast_groups == 1);
	CHECK(ops->mcast_leave(&tp, &group, 1) == 0);

	CHECK(ops->hook_register(&tp,
		GMTP_HAL_HOOK_MASK(GMTP_HAL_HOOK_PRE_ROUTING),
		steal_hook, &stolen) == 0);
	pkt = gmtp_hal_pkt_alloc(0, 36, 0);
	CHECK(gmtp_mock_tp_run_hooks(&tp, GMTP_HAL_HOOK_LOCAL_IN, pkt, &rx)
	      == GMTP_HAL_PASS);
	CHECK(gmtp_mock_tp_run_hooks(&tp, GMTP_HAL_HOOK_PRE_ROUTING, pkt, &rx)
	      == GMTP_HAL_CONSUMED && stolen == pkt);
	gmtp_hal_pkt_free(stolen);
	ops->hook_unregister(&tp, steal_hook, &stolen);
	CHECK(tp.nhooks == 0);
	CHECK(gmtp_mock_violations() == 0);
	CHECK(gmtp_mock_live_allocs() == 0);
}

/* ---------------------------------------------------------------- */
static void test_sock_upcalls(void)
{
	struct gmtp_mock_sock s = { .rcvbuf_limit = 10 };
	const struct gmtp_hal_sock_ops *ops = &gmtp_mock_sock_ops;
	gmtp_hal_lock_t l;

	gmtp_mock_reset();
	s.busy = true;
	CHECK(ops->enter(&s) == GMTP_EBUSY);      /* S2 */
	s.busy = false;
	CHECK(ops->enter(&s) == 0);
	CHECK(ops->deliver(&s, gmtp_hal_pkt_alloc(0, 8, 0)) == 0);
	CHECK(ops->deliver(&s, gmtp_hal_pkt_alloc(0, 8, 0)) == GMTP_ENOBUFS);
	ops->readable(&s);
	ops->state_change(&s, 1);
	ops->exit(&s);
	CHECK(s.delivered == 1 && s.readable == 1 && s.last_state == 1);
	CHECK(gmtp_mock_violations() == 0);

	ops->readable(&s);                        /* S3: outside enter() */
	CHECK(gmtp_mock_violations() == 1);

	gmtp_hal_lock_init(&l);
	gmtp_hal_lock(&l);
	(void)ops->enter(&s);                     /* L3: lock order */
	CHECK(gmtp_mock_violations() == 2);
	ops->exit(&s);
	gmtp_hal_unlock(&l);
	gmtp_hal_lock_destroy(&l);
	CHECK(gmtp_mock_live_allocs() == 0);
}

int main(void)
{
	test_version_clock_math();
	test_timers();
	test_memory();
	test_locks_atomics();
	test_work_rng_identity();
	test_packets();
	test_transport();
	test_sock_upcalls();
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	printf("test_hal_mock: all checks passed\n");
	return 0;
}
