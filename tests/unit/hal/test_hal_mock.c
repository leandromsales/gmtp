// SPDX-License-Identifier: GPL-2.0-only
/*
 * test_hal_mock.c - executable reading of the HAL contract
 * (docs/architecture/multi-os.md section 6) against the reference mock.
 *
 * Plain C11 with no test framework so it runs anywhere; issue #67 moves
 * it under the chosen framework (Unity or CMocka). Every function of
 * gmtp_hal.h and of gmtp_hal_mock.h is called at least once here.
 */
#include "gmtp_hal_mock.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

/* The last violation contains tag, and the count went up by exactly one. */
#define CHECK_VIOLATION(before, tag) do { \
	CHECK(gmtp_mock_violations() == (before) + 1); \
	CHECK(strstr(gmtp_mock_last_violation(), (tag)) != NULL); \
} while (0)

#define MS(x) ((uint64_t)(x) * 1000000u)

/* ---------------------------------------------------------------- */
static void test_version_clock_math(void)
{
	gmtp_mock_reset();
	CHECK((gmtp_hal_version() >> 16) == GMTP_HAL_VERSION_MAJOR);
	CHECK((gmtp_hal_version() & 0xffffu) == GMTP_HAL_VERSION_MINOR);
	CHECK(gmtp_hal_caps() ==
	      (GMTP_HAL_CAP_SLEEPABLE | GMTP_HAL_CAP_OBJ_CACHE));
	gmtp_mock_set_caps(GMTP_HAL_CAP_THREADS);
	CHECK(gmtp_hal_caps() == GMTP_HAL_CAP_THREADS);
	CHECK(gmtp_hal_now_ns() == 0 && gmtp_mock_now_ns() == 0);
	gmtp_mock_advance_ns(MS(1500));
	CHECK(gmtp_hal_now_ms32() == 1500);
	CHECK(gmtp_hal_div64_u64(10000000000ull, 3) == 3333333333ull);
	CHECK(gmtp_mock_violations() == 0);
	(void)gmtp_hal_div64_u64(1, 0);
	CHECK_VIOLATION(0, "div64");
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
		gmtp_hal_timer_arm(t, MS(10)); /* periodic = re-arm (ADR 6.5) */
}

static void self_cancel_cb(gmtp_hal_timer_t *t, void *arg)
{
	(void)arg;
	gmtp_hal_timer_cancel_sync(t); /* T4 violation on purpose */
}

static void test_timers(void)
{
	gmtp_hal_timer_t a, b, c, p, s, big;
	unsigned int v;

	gmtp_mock_reset();
	norder = 0;
	periodic_runs = 0;
	memset(&a, 0, sizeof(a));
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

	/* T6: a second init of a live timer is rejected, list intact. */
	CHECK(gmtp_hal_timer_init(&a, record_cb, (void *)9) == GMTP_EINVAL);
	CHECK_VIOLATION(0, "T6");
	gmtp_hal_timer_arm(&a, MS(1));
	gmtp_mock_advance_ns(MS(1));
	CHECK(norder == 3 && order[2] == 1);    /* old fn/arg kept */

	CHECK(gmtp_hal_timer_init(&p, periodic_cb, NULL) == 0);
	gmtp_hal_timer_arm(&p, MS(10));
	gmtp_mock_advance_ns(MS(1000));
	CHECK(periodic_runs == 5);

	/* T5: arm(UINT64_MAX) saturates instead of wrapping to "now". */
	CHECK(gmtp_hal_timer_init(&big, record_cb, (void *)7) == 0);
	gmtp_hal_timer_arm(&big, UINT64_MAX);
	gmtp_mock_advance_ns(MS(1000));
	CHECK(gmtp_hal_timer_pending(&big) && norder == 3);
	CHECK(gmtp_hal_timer_cancel(&big));

	v = gmtp_mock_violations();
	CHECK(gmtp_hal_timer_init(&s, self_cancel_cb, NULL) == 0);
	gmtp_hal_timer_arm(&s, 1);
	gmtp_mock_advance_ns(1);
	CHECK_VIOLATION(v, "T4");

	gmtp_hal_timer_cancel_sync(&b);         /* sleepable context: fine */
	CHECK(gmtp_mock_violations() == v + 1);

	gmtp_hal_timer_destroy(&a);
	gmtp_hal_timer_destroy(&b);
	gmtp_hal_timer_destroy(&c);
	gmtp_hal_timer_destroy(&p);
	gmtp_hal_timer_destroy(&s);
	gmtp_hal_timer_destroy(&big);
	CHECK(gmtp_mock_timers_pending() == 0);
	/* After destroy the storage may be initialised again. */
	CHECK(gmtp_hal_timer_init(&a, record_cb, NULL) == 0);
	gmtp_hal_timer_destroy(&a);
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
	CHECK(gmtp_hal_alloc(SIZE_MAX, 0) == NULL); /* overflow, no crash */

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
	CHECK_VIOLATION(0, "L2");
	gmtp_hal_free(p);
	gmtp_hal_lock(&l);                        /* recursive: L1 */
	CHECK_VIOLATION(1, "L1");
	gmtp_hal_unlock(&l);
	CHECK(gmtp_mock_locks_held() == 0);
	gmtp_hal_lock_destroy(&l);

	gmtp_hal_atomic32_store(&a, 7);
	CHECK(gmtp_hal_atomic32_load(&a) == 7);
	gmtp_hal_atomic32_store(&a, 0);
	CHECK(gmtp_hal_atomic32_add(&a, 5) == 5);
	CHECK(gmtp_hal_atomic32_add(&a, (uint32_t)-1) == 4);
	CHECK(gmtp_hal_atomic32_cas(&a, 4, 9));
	CHECK(!gmtp_hal_atomic32_cas(&a, 4, 1));
	CHECK(gmtp_hal_atomic32_load(&a) == 9);
}

/* ---------------------------------------------------------------- */
/* [sleepable] calls from [atomic] context are flagged (ADR 6.14).   */
static void work_fn_unused(gmtp_hal_work_t *w, void *arg)
{
	(void)w;
	(void)arg;
}

static unsigned int atomic_cb_violations;

static void sleepy_timer_cb(gmtp_hal_timer_t *t, void *arg)
{
	uint8_t id[GMTP_HAL_NODE_ID_LEN];
	unsigned int v = gmtp_mock_violations();

	(void)t;
	(void)arg;
	CHECK(gmtp_mock_atomic_depth() == 1);   /* T2 */
	(void)gmtp_hal_node_id(id);
	atomic_cb_violations = gmtp_mock_violations() - v;
}

static void test_atomic_context(void)
{
	gmtp_hal_timer_t t, other;
	gmtp_hal_work_t w;
	gmtp_hal_cache_t *c;
	struct gmtp_mock_tp tp;
	struct gmtp_hal_addr g = { .family = GMTP_HAL_AF_INET4 };
	unsigned int v;
	void *p;

	gmtp_mock_reset();
	gmtp_mock_tp_init(&tp);
	CHECK(gmtp_hal_timer_init(&t, sleepy_timer_cb, NULL) == 0);
	gmtp_hal_timer_arm(&t, 1);
	gmtp_mock_advance_ns(1);
	CHECK(atomic_cb_violations == 1);
	CHECK(strstr(gmtp_mock_last_violation(), "[atomic]") != NULL);
	CHECK(gmtp_mock_atomic_depth() == 0);

	CHECK(gmtp_hal_timer_init(&other, record_cb, NULL) == 0);
	CHECK(gmtp_hal_work_init(&w, work_fn_unused, NULL) == 0);
	gmtp_mock_enter_atomic();
	v = gmtp_mock_violations();
	p = gmtp_hal_alloc(4, 0);                /* [atomic]: allowed */
	CHECK(gmtp_mock_violations() == v);
	gmtp_hal_free(p);
	p = gmtp_hal_alloc(4, GMTP_HAL_ALLOC_MAY_SLEEP);
	CHECK_VIOLATION(v, "MAY_SLEEP");
	gmtp_hal_free(p);
	c = gmtp_hal_cache_create("c", 8);
	CHECK_VIOLATION(v + 1, "cache_create");
	gmtp_hal_cache_destroy(c);
	CHECK_VIOLATION(v + 2, "cache_destroy");
	gmtp_hal_timer_cancel_sync(&other);
	CHECK_VIOLATION(v + 3, "timer_cancel_sync");
	gmtp_hal_work_cancel_sync(&w);
	CHECK_VIOLATION(v + 4, "work_cancel_sync");
	CHECK(gmtp_mock_tp_ops.mcast_join(&tp, &g, 1) == 0);
	CHECK_VIOLATION(v + 5, "mcast_join");
	CHECK(gmtp_mock_tp_ops.mcast_leave(&tp, &g, 1) == 0);
	CHECK_VIOLATION(v + 6, "mcast_leave");
	gmtp_mock_exit_atomic();
	CHECK(gmtp_mock_atomic_depth() == 0);
	gmtp_mock_exit_atomic();                 /* unbalanced */
	CHECK_VIOLATION(v + 7, "exit_atomic");

	gmtp_hal_timer_destroy(&t);
	gmtp_hal_timer_destroy(&other);
	gmtp_hal_work_destroy(&w);
	CHECK(gmtp_mock_live_allocs() == 0);
}

/* ---------------------------------------------------------------- */
static unsigned int work_runs;

static void work_fn(gmtp_hal_work_t *w, void *arg)
{
	(void)arg;
	work_runs++;
	if (work_runs == 2)
		gmtp_hal_work_cancel_sync(w);   /* W2 violation on purpose */
}

static void test_work_rng_identity(void)
{
	gmtp_hal_work_t w;
	uint8_t r1[20], r2[20], id[GMTP_HAL_NODE_ID_LEN];
	static const uint8_t myid[GMTP_HAL_NODE_ID_LEN] = { 0xaa, 1, 2, 3 };
	struct gmtp_hal_addr la = { .family = GMTP_HAL_AF_INET4 };
	struct gmtp_hal_addr ra = { .family = GMTP_HAL_AF_INET4 };
	uint32_t s1, s2;

	gmtp_mock_reset();
	work_runs = 0;
	CHECK(gmtp_hal_work_init(&w, work_fn, NULL) == 0);
	CHECK(gmtp_hal_work_init(&w, work_fn, NULL) == GMTP_EINVAL); /* T6 */
	CHECK_VIOLATION(0, "T6");
	CHECK(gmtp_hal_work_queue(&w) == true);
	CHECK(gmtp_hal_work_queue(&w) == false);  /* already queued */
	CHECK(gmtp_mock_run_work() == 1 && work_runs == 1);
	CHECK(gmtp_hal_work_queue(&w) == true);
	gmtp_hal_work_cancel_sync(&w);            /* dequeues, sleepable */
	CHECK(gmtp_mock_violations() == 1);
	CHECK(gmtp_mock_run_work() == 0 && work_runs == 1);
	CHECK(gmtp_hal_work_queue(&w) == true);
	CHECK(gmtp_mock_run_work() == 1 && work_runs == 2);
	CHECK_VIOLATION(1, "W2");
	gmtp_hal_work_destroy(&w);

	gmtp_mock_seed(42);
	gmtp_hal_random_bytes(r1, sizeof(r1));
	gmtp_mock_seed(42);
	gmtp_hal_random_bytes(r2, sizeof(r2));
	CHECK(memcmp(r1, r2, sizeof(r1)) == 0);   /* deterministic tests */

	gmtp_mock_seed(7);
	s1 = gmtp_hal_initial_seq(&la, 1000, &ra, 2000);
	gmtp_mock_seed(7);
	s2 = gmtp_hal_initial_seq(&la, 1000, &ra, 2000);
	CHECK(s1 == s2);
	CHECK(gmtp_hal_initial_seq(&la, 1000, &ra, 2000) != s1);

	CHECK(gmtp_hal_node_id(id) == 0);
	CHECK(id[0] == 0 && id[15] == 15);
	gmtp_mock_set_node_id(myid);
	CHECK(gmtp_hal_node_id(id) == 0 && memcmp(id, myid, sizeof(id)) == 0);
}

/* ---------------------------------------------------------------- */
static void test_log_assert(void)
{
	int x = 1;

	gmtp_mock_reset();
	gmtp_hal_log(GMTP_HAL_LOG_WARN, "relay %u lost %s", 3u, "peer");
	gmtp_hal_log(GMTP_HAL_LOG_DEBUG, "d");
	gmtp_hal_log(GMTP_HAL_LOG_WARN, "again");
	CHECK(gmtp_mock_log_count(GMTP_HAL_LOG_WARN) == 2);
	CHECK(gmtp_mock_log_count(GMTP_HAL_LOG_DEBUG) == 1);
	CHECK(gmtp_mock_log_count(GMTP_HAL_LOG_ERR) == 0);
	CHECK(strcmp(gmtp_mock_last_log(), "again") == 0);

	GMTP_HAL_ASSERT(x == 1);
	CHECK(gmtp_mock_asserts() == 0 && gmtp_mock_violations() == 0);
	GMTP_HAL_ASSERT(x == 2);
	CHECK(gmtp_mock_asserts() == 1);
	CHECK_VIOLATION(0, "x == 2");
	gmtp_hal_assert_fail("direct", "f.c", 7);
	CHECK(gmtp_mock_asserts() == 2);
	CHECK(strstr(gmtp_mock_last_violation(), "f.c:7") != NULL);
}

/* ---------------------------------------------------------------- */
static void test_packets(void)
{
	static const uint8_t v[8] = { 0x00, 0x01, 0xf2, 0x03,
				      0xf4, 0xf5, 0xf6, 0xf7 };
	gmtp_hal_pkt_t *pkt, *cl, *cp;
	uint8_t *h, out[8];

	gmtp_mock_reset();
	pkt = gmtp_hal_pkt_alloc(36, 8, 0);
	CHECK(pkt != NULL);
	if (!pkt)
		return;
	CHECK(gmtp_hal_pkt_len(pkt) == 8 && gmtp_hal_pkt_headroom(pkt) == 36);
	CHECK(gmtp_hal_pkt_tailroom(pkt) == 0);
	CHECK(gmtp_hal_pkt_copy_in(pkt, 0, v, 8) == 0);

	h = gmtp_hal_pkt_push(pkt, 36);           /* 36-byte fixed header */
	CHECK(h != NULL && gmtp_hal_pkt_len(pkt) == 44);
	CHECK(gmtp_hal_pkt_push(pkt, 1) == NULL); /* P4: no headroom left */
	CHECK(gmtp_hal_pkt_put(pkt, 1) == NULL);  /* P4: no tailroom */
	CHECK(gmtp_hal_pkt_contig(pkt, 36) != NULL);
	CHECK(gmtp_hal_pkt_contig(pkt, 45) == NULL);
	CHECK(gmtp_hal_pkt_pull(pkt, 36) != NULL);
	CHECK(gmtp_hal_pkt_pull(pkt, 9) == NULL);
	CHECK(gmtp_hal_pkt_copy_out(pkt, 0, out, 8) == 0);
	CHECK(memcmp(out, v, 8) == 0);
	CHECK(gmtp_hal_pkt_copy_out(pkt, 4, out, 8) == GMTP_EINVAL);
	CHECK(gmtp_hal_pkt_trim(pkt, 9) == GMTP_EINVAL);
	CHECK(gmtp_hal_pkt_trim(pkt, 4) == 0 && gmtp_hal_pkt_len(pkt) == 4);
	CHECK(gmtp_hal_pkt_tailroom(pkt) == 4);
	CHECK(gmtp_hal_pkt_put(pkt, 2) != NULL && gmtp_hal_pkt_len(pkt) == 6);
	memset(gmtp_hal_pkt_cb(pkt), 0x11, GMTP_HAL_PKT_CB_SIZE);

	/* P3: a clone is shared; P5: clone and copy copy the CB. */
	cl = gmtp_hal_pkt_clone(pkt, 0);
	CHECK(cl != NULL);
	CHECK(((uint8_t *)gmtp_hal_pkt_cb(cl))[0] == 0x11);
	CHECK(gmtp_hal_pkt_copy_in(cl, 0, v, 1) == GMTP_EINVAL);
	CHECK_VIOLATION(0, "P3");
	CHECK(gmtp_hal_pkt_push(pkt, 1) == NULL);  /* original shared too */
	CHECK_VIOLATION(1, "P3");
	cp = gmtp_hal_pkt_copy(cl, 0);
	CHECK(cp != NULL);
	CHECK(gmtp_hal_pkt_copy_in(cp, 0, v, 1) == 0); /* private copy */
	CHECK(((uint8_t *)gmtp_hal_pkt_cb(cp))[0] == 0x11);

	/* make_writable() unshares; the other handle keeps the old data. */
	h = gmtp_hal_pkt_make_writable(cl, 2, 0);
	CHECK(h != NULL);
	CHECK(gmtp_hal_pkt_make_writable(cl, 7, 0) == NULL);  /* n > len */
	CHECK(gmtp_hal_pkt_copy_in(cl, 0, "\x99", 1) == 0);
	CHECK(gmtp_hal_pkt_copy_out(pkt, 0, out, 1) == 0 && out[0] == 0x00);
	CHECK(gmtp_hal_pkt_copy_in(pkt, 0, v, 1) == 0); /* sole owner now */
	CHECK(gmtp_mock_violations() == 2);
	gmtp_hal_pkt_free(cl);
	gmtp_hal_pkt_free(cp);
	gmtp_hal_pkt_free(pkt);
	gmtp_hal_pkt_free(NULL);
	CHECK(gmtp_mock_live_allocs() == 0);

	/* make_writable() failure leaves the packet valid and shared. */
	pkt = gmtp_hal_pkt_alloc(0, 4, 0);
	cl = gmtp_hal_pkt_clone(pkt, 0);
	gmtp_mock_fail_alloc_nth(1);
	CHECK(gmtp_hal_pkt_make_writable(cl, 4, 0) == NULL);
	CHECK(gmtp_hal_pkt_len(cl) == 4);
	gmtp_hal_pkt_free(cl);
	gmtp_hal_pkt_free(pkt);

	/* Overflowing sizes fail cleanly (no wrap, no leak). */
	CHECK(gmtp_hal_pkt_alloc(SIZE_MAX, 2, 0) == NULL);
	CHECK(gmtp_hal_pkt_alloc(2, SIZE_MAX, 0) == NULL);
	CHECK(gmtp_mock_live_allocs() == 0);
	CHECK(gmtp_mock_violations() == 2);
}

/* ---------------------------------------------------------------- */
static void test_checksum(void)
{
	/* RFC 1071 section 3 example: 00 01 f2 03 f4 f5 f6 f7 -> ddf2 */
	static const uint8_t v[8] = { 0x00, 0x01, 0xf2, 0x03,
				      0xf4, 0xf5, 0xf6, 0xf7 };
	static const uint8_t ff = 0xff;
	gmtp_hal_pkt_t *pkt;
	gmtp_hal_csum_t s;

	gmtp_mock_reset();
	pkt = gmtp_hal_pkt_alloc(0, 8, 0);
	CHECK(pkt && gmtp_hal_pkt_copy_in(pkt, 0, v, 8) == 0);
	if (!pkt)
		return;
	CHECK(gmtp_hal_csum_fold(GMTP_HAL_CSUM_INIT) == 0);
	s = gmtp_hal_pkt_csum(pkt, 0, 8, GMTP_HAL_CSUM_INIT);
	CHECK(gmtp_hal_csum_fold(s) == 0xddf2u);
	CHECK(gmtp_hal_csum_fold(gmtp_hal_csum_buf(v, 8, GMTP_HAL_CSUM_INIT))
	      == 0xddf2u);
	/* On-wire field = complement of the folded sum (C3). */
	CHECK((uint16_t)~gmtp_hal_csum_fold(s) == 0x220du);

	/* Odd length: 0001 + f200 = f201 (last byte is a high byte). */
	s = gmtp_hal_pkt_csum(pkt, 0, 3, GMTP_HAL_CSUM_INIT);
	CHECK(gmtp_hal_csum_fold(s) == 0xf201u);

	/* Odd offset: 01f2 + 03f4 + f5f6 + f700 = 1f2dc -> f2dd. */
	s = gmtp_hal_pkt_csum(pkt, 1, 7, GMTP_HAL_CSUM_INIT);
	CHECK(gmtp_hal_csum_fold(s) == 0xf2ddu);

	/* Chaining over odd and even splits equals the whole (C2). */
	for (size_t cut = 0; cut <= 8; cut++) {
		s = gmtp_hal_pkt_csum(pkt, 0, cut, GMTP_HAL_CSUM_INIT);
		s = gmtp_hal_pkt_csum(pkt, cut, 8 - cut, s);
		CHECK(gmtp_hal_csum_fold(s) == 0xddf2u);
	}
	s = gmtp_hal_pkt_csum(pkt, 0, 1, GMTP_HAL_CSUM_INIT);
	s = gmtp_hal_csum_buf(v + 1, 2, s);
	s = gmtp_hal_pkt_csum(pkt, 3, 5, s);
	CHECK(gmtp_hal_csum_fold(s) == 0xddf2u);

	/* Carry of an odd tail byte (mock representation, see mock.h):
	 * 0xffffffff + 0xff00 = 0x1_0000_feff -> end-around -> 0x0000ff00. */
	s = gmtp_hal_csum_buf(&ff, 1, (gmtp_hal_csum_t)0xffffffffu);
	CHECK((uint32_t)s == 0x0000ff00u);
	CHECK((s & GMTP_MOCK_CSUM_ODD) != 0);
	CHECK(gmtp_hal_csum_fold(s) == 0xff00u);

	CHECK(gmtp_mock_violations() == 0);
	(void)gmtp_hal_pkt_csum(pkt, 4, 5, GMTP_HAL_CSUM_INIT);
	CHECK_VIOLATION(0, "out of bounds");
	gmtp_hal_pkt_free(pkt);
	CHECK(gmtp_mock_live_allocs() == 0);
}

/* ---------------------------------------------------------------- */
/* Hooks. The arg of each hook selects its behaviour.                */
enum hook_mode {
	HM_PASS, HM_DROP, HM_TAKE, HM_CONSUME_NO_TAKE, HM_TAKE_THEN_PASS,
	HM_REWRITE, HM_BAD_L2, HM_FREE_BORROWED, HM_CB_BORROWED,
	HM_UNREGISTER, HM_SLEEPY, HM_KEEP_COPY, HM_TX_TAKEN,
	HM_CUSTOM, HM_DELIVER_BORROWED
};

static struct {
	enum hook_mode mode;
	gmtp_hal_pkt_t *kept;
	struct gmtp_mock_tp *tp;
	unsigned int calls;
	void *cb_seen;
	uint32_t valid_seen;
	uint8_t ttl_seen[8];
	/* HM_CUSTOM: copy tmpl to out, return REPEAT repeat_left times,
	 * then verdict. */
	struct gmtp_hal_hook_out tmpl;
	int verdict;
	unsigned int repeat_left;
	struct gmtp_mock_sock sock;
} H;

static enum gmtp_hal_verdict test_hook(void *arg,
		enum gmtp_hal_hook_point point, gmtp_hal_pkt_t *pkt,
		const struct gmtp_hal_hook_meta *meta,
		struct gmtp_hal_hook_out *out)
{
	struct gmtp_hal_tx_meta tx = { .dir = GMTP_HAL_TX_DIR_ROUTE };
	uint8_t *h;

	(void)arg;
	(void)point;
	H.calls++;
	H.valid_seen = meta->valid;
	if (H.calls <= 8)
		H.ttl_seen[H.calls - 1] = meta->ttl;
	CHECK(gmtp_mock_atomic_depth() == 1);
	CHECK(out->rewrite == 0);                 /* zeroed by the adapter */
	switch (H.mode) {
	case HM_PASS:
		return GMTP_HAL_PASS;
	case HM_DROP:
		return GMTP_HAL_DROP;
	case HM_TAKE:
		CHECK(gmtp_hal_pkt_take(pkt) == 0);
		H.cb_seen = gmtp_hal_pkt_cb(pkt);   /* available after take */
		H.kept = pkt;
		return GMTP_HAL_CONSUMED;
	case HM_CONSUME_NO_TAKE:
		H.kept = pkt;
		return GMTP_HAL_CONSUMED;
	case HM_TAKE_THEN_PASS:
		CHECK(gmtp_hal_pkt_take(pkt) == 0);
		H.kept = pkt;
		return GMTP_HAL_PASS;
	case HM_REWRITE:
		/* jump_over_gmtp_intra(): GMTP dport by the core, IP daddr,
		 * TTL and link layer by the adapter. */
		h = gmtp_hal_pkt_make_writable(pkt, 10, 0);
		CHECK(h != NULL);
		if (h) {
			h[8] = 0x12;
			h[9] = 0x34;
		}
		out->rewrite = GMTP_HAL_RW_DST_ADDR | GMTP_HAL_RW_TTL |
			       GMTP_HAL_RW_L2;
		out->dst = meta->dst;
		out->dst.bytes[3] = 99;
		out->ttl = 64;
		out->l2 = GMTP_HAL_L2_SRC_FROM_DST;
		return GMTP_HAL_PASS_REWRITTEN;
	case HM_BAD_L2:
		out->rewrite = GMTP_HAL_RW_L2 | GMTP_HAL_RW_ENCAP_DPORT;
		out->l2 = GMTP_HAL_L2_SWAP;
		return GMTP_HAL_PASS_REWRITTEN;
	case HM_FREE_BORROWED:
		gmtp_hal_pkt_free(pkt);
		CHECK(gmtp_mock_tp_ops.tx(H.tp, pkt, &tx) == GMTP_EINVAL);
		return GMTP_HAL_PASS;
	case HM_CB_BORROWED:
		H.cb_seen = gmtp_hal_pkt_cb(pkt);
		H.kept = gmtp_hal_pkt_copy(pkt, 0);  /* owned copy, CB zero */
		return GMTP_HAL_PASS;
	case HM_UNREGISTER:
		gmtp_mock_tp_ops.hook_unregister(H.tp, test_hook, NULL);
		return GMTP_HAL_PASS;
	case HM_SLEEPY:
		(void)gmtp_mock_tp_ops.hook_register(H.tp, 1, test_hook, &H);
		return GMTP_HAL_PASS;
	case HM_KEEP_COPY:
		H.kept = pkt;                          /* H3 breach later */
		return GMTP_HAL_PASS;
	case HM_TX_TAKEN:
		CHECK(gmtp_hal_pkt_take(pkt) == 0);
		CHECK(gmtp_mock_tp_ops.tx(H.tp, pkt, &tx) == 0);
		return GMTP_HAL_CONSUMED;
	case HM_CUSTOM:
		*out = H.tmpl;
		if (H.repeat_left) {
			H.repeat_left--;
			return GMTP_HAL_REPEAT;
		}
		return (enum gmtp_hal_verdict)H.verdict;
	case HM_DELIVER_BORROWED:
		/* H3: a borrowed packet cannot be queued to the socket. */
		CHECK(gmtp_mock_sock_ops.deliver(&H.sock, pkt) == GMTP_EINVAL);
		return GMTP_HAL_PASS;
	}
	return GMTP_HAL_PASS;
}

static gmtp_hal_pkt_t *hook_pkt(void)
{
	gmtp_hal_pkt_t *p = gmtp_hal_pkt_alloc(0, 36, GMTP_HAL_ALLOC_ZERO);

	CHECK(p != NULL);
	return p;
}

static enum gmtp_hal_verdict run(struct gmtp_mock_tp *tp,
				 enum hook_mode mode, gmtp_hal_pkt_t *p,
				 const struct gmtp_hal_hook_meta *m)
{
	H.mode = mode;
	H.kept = NULL;
	H.cb_seen = NULL;
	return gmtp_mock_tp_run_hooks(tp, GMTP_HAL_HOOK_PRE_ROUTING, p, m);
}

/* Run a HM_CUSTOM hook once; the packet goes back to the stack. */
static enum gmtp_hal_verdict run_custom(struct gmtp_mock_tp *tp, int verdict,
		const struct gmtp_hal_hook_out *tmpl, unsigned int repeats,
		const struct gmtp_hal_hook_meta *m)
{
	gmtp_hal_pkt_t *p = hook_pkt();
	enum gmtp_hal_verdict v;

	H.tmpl = *tmpl;
	H.verdict = verdict;
	H.repeat_left = repeats;
	H.calls = 0;
	v = run(tp, HM_CUSTOM, p, m);
	gmtp_mock_stack_free(p);
	return v;
}

static void test_transport(void)
{
	struct gmtp_mock_tp tp;
	const struct gmtp_hal_transport_ops *ops = &gmtp_mock_tp_ops;
	struct gmtp_hal_tx_meta tx = { .dir = GMTP_HAL_TX_DIR_ROUTE };
	struct gmtp_hal_route rt;
	struct gmtp_hal_addr group = { .family = GMTP_HAL_AF_INET4 };
	struct gmtp_hal_addr a;
	gmtp_hal_pkt_t *pkt, *ref;
	unsigned int v;

	gmtp_mock_reset();
	gmtp_mock_tp_init(&tp);
	CHECK(ops->version == GMTP_HAL_VERSION);
	CHECK(ops->size == sizeof(*ops) && ops->kind == GMTP_HAL_TP_UDP);
	CHECK(strcmp(ops->name, "mock") == 0);
	CHECK(ops->route_lookup(&tp, &group, &rt) == 0 && rt.mtu == 1500);
	tp.route_err = GMTP_EHOSTUNREACH;
	CHECK(ops->route_lookup(&tp, &group, &rt) == GMTP_EHOSTUNREACH);
	tp.route_err = 0;

	CHECK(ops->iface_addr(&tp, 1, GMTP_HAL_AF_INET4, &a) == 0);
	CHECK(a.family == GMTP_HAL_AF_INET4 && a.bytes[0] == 192 &&
	      a.bytes[3] == 1);
	CHECK(ops->iface_addr(&tp, 2, GMTP_HAL_AF_INET4, &a) ==
	      GMTP_EADDRNOTAVAIL);
	CHECK(ops->iface_addr(&tp, 1, GMTP_HAL_AF_INET6, &a) ==
	      GMTP_EADDRNOTAVAIL);

	pkt = gmtp_hal_pkt_alloc(ops->tx_headroom(&tp), 36, 0);
	CHECK(pkt != NULL);
	CHECK(ops->tx(&tp, pkt, &tx) == 0 && tp.ntx == 1);
	tp.tx_err = GMTP_EHOSTUNREACH;
	pkt = gmtp_hal_pkt_alloc(ops->tx_headroom(&tp), 36, 0);
	CHECK(ops->tx(&tp, pkt, &tx) == GMTP_EHOSTUNREACH); /* consumed */
	tp.tx_err = 0;

	/* ref_pkt is borrowed for the call: caller still owns it after. */
	ref = gmtp_hal_pkt_alloc(0, 36, 0);
	pkt = gmtp_hal_pkt_alloc(ops->tx_headroom(&tp), 36, 0);
	tx.dir = GMTP_HAL_TX_DIR_BACKWARD;
	tx.ref_pkt = ref;
	CHECK(ops->tx(&tp, pkt, &tx) == 0 && tp.ntx == 2);
	CHECK(tp.tx[1].had_ref_pkt && tp.tx[1].meta.ref_pkt == NULL);
	CHECK(gmtp_hal_pkt_len(ref) == 36);
	gmtp_hal_pkt_free(ref);
	tx.ref_pkt = NULL;                        /* dir without ref_pkt */
	pkt = gmtp_hal_pkt_alloc(ops->tx_headroom(&tp), 36, 0);
	CHECK(ops->tx(&tp, pkt, &tx) == 0);
	CHECK_VIOLATION(0, "ref_pkt");
	tx.dir = GMTP_HAL_TX_DIR_ROUTE;
	gmtp_mock_tp_clear(&tp);
	CHECK(tp.ntx == 0 && gmtp_mock_live_allocs() == 0);

	/* TX_F_L2_DST (output-inter.c:179): send to a stored link address. */
	tx.flags = GMTP_HAL_TX_F_L2_DST;
	tx.l2_len = 6;
	memcpy(tx.l2_dst, "\x02\x00\x00\x00\x00\x09", 6);
	pkt = gmtp_hal_pkt_alloc(ops->tx_headroom(&tp), 36, 0);
	v = gmtp_mock_violations();
	CHECK(ops->tx(&tp, pkt, &tx) == 0 && tp.ntx == 1);
	CHECK(gmtp_mock_violations() == v);
	CHECK((tp.tx[0].meta.flags & GMTP_HAL_TX_F_L2_DST) &&
	      tp.tx[0].meta.l2_len == 6 && tp.tx[0].meta.l2_dst[5] == 9);
	tp.caps &= ~(uint32_t)GMTP_HAL_TP_CAP_L2_REUSE;
	pkt = gmtp_hal_pkt_alloc(ops->tx_headroom(&tp), 36, 0);
	v = gmtp_mock_violations();
	CHECK(ops->tx(&tp, pkt, &tx) == 0);
	CHECK_VIOLATION(v, "without L2_REUSE");
	tp.caps = gmtp_mock_tp_ops.caps;
	v = gmtp_mock_violations();
	tx.l2_len = 0;                            /* bad length */
	pkt = gmtp_hal_pkt_alloc(ops->tx_headroom(&tp), 36, 0);
	CHECK(ops->tx(&tp, pkt, &tx) == 0);
	CHECK_VIOLATION(v, "L2_DST");
	tx.l2_len = GMTP_HAL_LLADDR_MAX + 1;
	pkt = gmtp_hal_pkt_alloc(ops->tx_headroom(&tp), 36, 0);
	CHECK(ops->tx(&tp, pkt, &tx) == 0);
	CHECK(gmtp_mock_violations() == v + 2);
	tx.flags = 0;
	tx.l2_len = 0;
	gmtp_mock_tp_clear(&tp);
	CHECK(gmtp_mock_live_allocs() == 0);

	CHECK(ops->mcast_join(&tp, &group, 1) == 0 && tp.mcast_groups == 1);
	CHECK(ops->mcast_leave(&tp, &group, 1) == 0);
	CHECK(ops->mcast_leave(&tp, &group, 1) == GMTP_ENOENT);
	CHECK(gmtp_mock_violations() == 4);   /* ref_pkt + L2_REUSE + two L2_DST */
}

static void test_hooks(void)
{
	struct gmtp_mock_tp tp;
	const struct gmtp_hal_transport_ops *ops = &gmtp_mock_tp_ops;
	struct gmtp_hal_hook_meta m = {
		.src = { .family = GMTP_HAL_AF_INET4, .bytes = { 10, 0, 0, 1 } },
		.dst = { .family = GMTP_HAL_AF_INET4, .bytes = { 10, 0, 0, 2 } },
		.ip_proto = 100, .ttl = 3,
		.valid = GMTP_HAL_HM_V_TTL | GMTP_HAL_HM_V_IFINDEX_IN |
			 GMTP_HAL_HM_V_L2,
		.ifindex_in = 1,
	};
	gmtp_hal_pkt_t *p, *cl;
	const uint8_t *d;
	size_t len;
	unsigned int v;

	gmtp_mock_reset();
	gmtp_mock_tp_init(&tp);
	memset(&H, 0, sizeof(H));
	H.tp = &tp;
	CHECK(ops->hook_register(&tp,
		GMTP_HAL_HOOK_MASK(GMTP_HAL_HOOK_PRE_ROUTING),
		test_hook, NULL) == 0);

	/* Hook not registered for LOCAL_IN: PASS without a call. */
	p = hook_pkt();
	H.mode = HM_DROP;
	CHECK(gmtp_mock_tp_run_hooks(&tp, GMTP_HAL_HOOK_LOCAL_IN, p, &m)
	      == GMTP_HAL_PASS && H.calls == 0);
	gmtp_mock_stack_free(p);

	/* PASS: back to the stack; H2 meta seen. */
	p = hook_pkt();
	CHECK(run(&tp, HM_PASS, p, &m) == GMTP_HAL_PASS && H.calls == 1);
	CHECK(H.valid_seen == m.valid);
	gmtp_mock_stack_free(p);

	/* DROP: the adapter (mock) frees the packet. */
	p = hook_pkt();
	CHECK(run(&tp, HM_DROP, p, &m) == GMTP_HAL_DROP);
	CHECK(gmtp_mock_live_allocs() == 0);

	/* CONSUMED after take(): core owns it, CB available and zeroed even
	 * though the stack had dirtied it (P5). */
	p = hook_pkt();
	memset(gmtp_hal_pkt_cb(p), 0xaa, GMTP_HAL_PKT_CB_SIZE);
	CHECK(run(&tp, HM_TAKE, p, &m) == GMTP_HAL_CONSUMED && H.kept == p);
	CHECK(H.cb_seen != NULL);
	for (unsigned int i = 0; H.cb_seen && i < GMTP_HAL_PKT_CB_SIZE; i++)
		CHECK(((uint8_t *)H.cb_seen)[i] == 0);
	gmtp_hal_pkt_free(p);

	/* take() and send inside the hook, then CONSUMED. */
	p = hook_pkt();
	CHECK(run(&tp, HM_TX_TAKEN, p, &m) == GMTP_HAL_CONSUMED);
	CHECK(tp.ntx == 1);
	gmtp_mock_tp_clear(&tp);
	CHECK(gmtp_mock_violations() == 0);
	CHECK(gmtp_mock_live_allocs() == 0);

	/* PASS_REWRITTEN on a stack-cloned packet (skb_cloned()). */
	p = hook_pkt();
	cl = gmtp_hal_pkt_clone(p, 0);             /* another holder */
	CHECK(run(&tp, HM_REWRITE, p, &m) == GMTP_HAL_PASS_REWRITTEN);
	CHECK(tp.rewrites == 1);
	CHECK(tp.last_rewrite.rewrite ==
	      (GMTP_HAL_RW_DST_ADDR | GMTP_HAL_RW_TTL | GMTP_HAL_RW_L2));
	CHECK(tp.last_rewrite.ttl == 64 && tp.last_rewrite.dst.bytes[3] == 99);
	CHECK(tp.last_rewrite.l2 == GMTP_HAL_L2_SRC_FROM_DST);
	d = gmtp_mock_pkt_data(p, &len);
	CHECK(len == 36 && d[8] == 0x12 && d[9] == 0x34);
	d = gmtp_mock_pkt_data(cl, &len);
	CHECK(d[8] == 0 && d[9] == 0);            /* clone unaffected (P3) */
	gmtp_mock_stack_free(p);
	gmtp_hal_pkt_free(cl);
	CHECK(gmtp_mock_violations() == 0);
	CHECK(gmtp_mock_live_allocs() == 0);

	/* H5: L2 rewrite without HM_V_L2, encap rewrite without ENCAP. */
	m.valid = GMTP_HAL_HM_V_TTL;
	p = hook_pkt();
	v = gmtp_mock_violations();
	CHECK(run(&tp, HM_BAD_L2, p, &m) == GMTP_HAL_PASS_REWRITTEN);
	CHECK(gmtp_mock_violations() == v + 2);
	CHECK(strstr(gmtp_mock_last_violation(), "H5") != NULL);
	gmtp_mock_stack_free(p);
	m.valid = GMTP_HAL_HM_V_TTL | GMTP_HAL_HM_V_L2;

	/* ---- every in-place change of gmtp-inter/{input,output}-inter.c ---- */
	{
		struct gmtp_hal_hook_out t;
		static const uint8_t mac[6] = { 2, 0, 0, 0, 0, 7 };

		m.valid = GMTP_HAL_HM_V_TTL | GMTP_HAL_HM_V_L2 |
			  GMTP_HAL_HM_V_ENCAP;
		m.l2_len = 6;

		/* output-inter.c:40-43: iph->saddr := my_addr, ttl 64. */
		memset(&t, 0, sizeof(t));
		t.rewrite = GMTP_HAL_RW_SRC_ADDR | GMTP_HAL_RW_TTL;
		t.src = m.src;
		t.src.bytes[3] = 9;
		t.ttl = 64;
		v = gmtp_mock_violations();
		tp.rewrites = 0;
		CHECK(run_custom(&tp, GMTP_HAL_PASS_REWRITTEN, &t, 0, &m) ==
		      GMTP_HAL_PASS_REWRITTEN);
		CHECK(gmtp_mock_violations() == v && tp.rewrites == 1);
		CHECK(tp.last_rewrite.rewrite == t.rewrite &&
		      tp.last_rewrite.src.bytes[3] == 9);

		/* output-inter.c:318: swap(iph->saddr, iph->daddr). */
		memset(&t, 0, sizeof(t));
		t.rewrite = GMTP_HAL_RW_SRC_ADDR | GMTP_HAL_RW_DST_ADDR;
		t.src = m.dst;
		t.dst = m.src;
		CHECK(run_custom(&tp, GMTP_HAL_PASS_REWRITTEN, &t, 0, &m) ==
		      GMTP_HAL_PASS_REWRITTEN);
		CHECK(gmtp_mock_violations() == v);
		CHECK(tp.last_rewrite.src.bytes[3] == 2 &&
		      tp.last_rewrite.dst.bytes[3] == 1);

		/* input-inter.c:482: eth->h_dest := stored MAC. */
		memset(&t, 0, sizeof(t));
		t.rewrite = GMTP_HAL_RW_L2;
		t.l2 = GMTP_HAL_L2_SET_DST;
		t.l2_len = 6;
		memcpy(t.l2_dst, mac, 6);
		CHECK(run_custom(&tp, GMTP_HAL_PASS_REWRITTEN, &t, 0, &m) ==
		      GMTP_HAL_PASS_REWRITTEN);
		CHECK(gmtp_mock_violations() == v);
		CHECK(tp.last_rewrite.l2 == GMTP_HAL_L2_SET_DST &&
		      tp.last_rewrite.l2_len == 6 &&
		      memcmp(tp.last_rewrite.l2_dst, mac, 6) == 0);

		/* input-inter.c:769: skb->dev := entry->dev_out. */
		memset(&t, 0, sizeof(t));
		t.rewrite = GMTP_HAL_RW_OIF;
		t.ifindex_out = 3;
		CHECK(run_custom(&tp, GMTP_HAL_PASS_REWRITTEN, &t, 0, &m) ==
		      GMTP_HAL_PASS_REWRITTEN);
		CHECK(gmtp_mock_violations() == v);
		CHECK(tp.last_rewrite.ifindex_out == 3);

		/* output-inter.c:391/410: NF_REPEAT, here after two rewrites. */
		memset(&t, 0, sizeof(t));
		t.rewrite = GMTP_HAL_RW_TTL;
		t.ttl = 64;
		tp.rewrites = 0;
		tp.repeats = 0;
		CHECK(run_custom(&tp, GMTP_HAL_PASS_REWRITTEN, &t, 2, &m) ==
		      GMTP_HAL_PASS_REWRITTEN);
		CHECK(H.calls == 3 && tp.repeats == 2 && tp.rewrites == 3);
		CHECK(gmtp_mock_violations() == v);
		memset(&t, 0, sizeof(t));
		CHECK(run_custom(&tp, GMTP_HAL_PASS, &t, 3, &m) ==
		      GMTP_HAL_PASS);                    /* plain repeat */
		CHECK(H.calls == 4 && gmtp_mock_violations() == v);

		/* H2/H6: after a rewrite, REPEAT still sees the entry meta
		 * (ttl 3), not the rewritten value (64). */
		memset(&t, 0, sizeof(t));
		t.rewrite = GMTP_HAL_RW_TTL;
		t.ttl = 64;
		CHECK(m.ttl == 3);
		CHECK(run_custom(&tp, GMTP_HAL_PASS_REWRITTEN, &t, 1, &m) ==
		      GMTP_HAL_PASS_REWRITTEN);
		CHECK(H.calls == 2 && H.ttl_seen[0] == 3 &&
		      H.ttl_seen[1] == 3);
		CHECK(gmtp_mock_violations() == v);

		/* H5: rewrite without TP_CAP_HOOK_REWRITE. */
		tp.caps &= ~(uint32_t)GMTP_HAL_TP_CAP_HOOK_REWRITE;
		v = gmtp_mock_violations();
		memset(&t, 0, sizeof(t));
		t.rewrite = GMTP_HAL_RW_TTL;
		t.ttl = 64;
		(void)run_custom(&tp, GMTP_HAL_PASS_REWRITTEN, &t, 0, &m);
		CHECK_VIOLATION(v, "without HOOK_REWRITE");
		tp.caps = gmtp_mock_tp_ops.caps;
		v = gmtp_mock_violations();

		/* H6: a hook that never stops repeating is cut off. */
		CHECK(run_custom(&tp, GMTP_HAL_PASS, &t,
				 GMTP_HAL_REPEAT_MAX + 5, &m) == GMTP_HAL_PASS);
		CHECK_VIOLATION(v, "H6");
		CHECK(H.calls == GMTP_HAL_REPEAT_MAX + 1);

		/* H5 negatives, one violation each. */
		v = gmtp_mock_violations();
		memset(&t, 0, sizeof(t));
		t.rewrite = 1u << 20;                    /* unknown flag */
		(void)run_custom(&tp, GMTP_HAL_PASS_REWRITTEN, &t, 0, &m);
		CHECK_VIOLATION(v, "unknown rewrite flag");

		v = gmtp_mock_violations();
		memset(&t, 0, sizeof(t));
		t.rewrite = GMTP_HAL_RW_TTL;             /* verdict PASS */
		t.ttl = 64;
		(void)run_custom(&tp, GMTP_HAL_PASS, &t, 0, &m);
		CHECK_VIOLATION(v, "without PASS_REWRITTEN");

		v = gmtp_mock_violations();
		memset(&t, 0, sizeof(t));
		t.rewrite = GMTP_HAL_RW_DST_ADDR;        /* IPv6 on IPv4 */
		t.dst.family = GMTP_HAL_AF_INET6;
		(void)run_custom(&tp, GMTP_HAL_PASS_REWRITTEN, &t, 0, &m);
		CHECK_VIOLATION(v, "destination of another family");

		v = gmtp_mock_violations();
		memset(&t, 0, sizeof(t));
		t.rewrite = GMTP_HAL_RW_SRC_ADDR;
		t.src.family = GMTP_HAL_AF_INET6;
		(void)run_custom(&tp, GMTP_HAL_PASS_REWRITTEN, &t, 0, &m);
		CHECK_VIOLATION(v, "source of another family");

		v = gmtp_mock_violations();
		memset(&t, 0, sizeof(t));
		t.rewrite = GMTP_HAL_RW_L2;
		t.l2 = GMTP_HAL_L2_SET_DST;              /* l2_len 0 */
		(void)run_custom(&tp, GMTP_HAL_PASS_REWRITTEN, &t, 0, &m);
		CHECK_VIOLATION(v, "bad address length");
		v = gmtp_mock_violations();
		t.l2_len = GMTP_HAL_LLADDR_MAX + 1;
		(void)run_custom(&tp, GMTP_HAL_PASS_REWRITTEN, &t, 0, &m);
		CHECK_VIOLATION(v, "bad address length");

		v = gmtp_mock_violations();
		memset(&t, 0, sizeof(t));
		t.rewrite = GMTP_HAL_RW_L2;
		t.l2 = (uint8_t)(GMTP_HAL_L2_SET_DST + 1); /* bound, not +N */
		(void)run_custom(&tp, GMTP_HAL_PASS_REWRITTEN, &t, 0, &m);
		CHECK_VIOLATION(v, "unknown L2 action");

		v = gmtp_mock_violations();
		memset(&t, 0, sizeof(t));
		t.rewrite = GMTP_HAL_RW_L2;
		t.l2 = GMTP_HAL_L2_SET_DST;
		t.l2_len = 4;                            /* meta->l2_len is 6 */
		memcpy(t.l2_dst, mac, 4);
		(void)run_custom(&tp, GMTP_HAL_PASS_REWRITTEN, &t, 0, &m);
		CHECK_VIOLATION(v, "does not match the link");

		v = gmtp_mock_violations();
		memset(&t, 0, sizeof(t));
		t.rewrite = GMTP_HAL_RW_OIF;             /* ifindex 0 */
		(void)run_custom(&tp, GMTP_HAL_PASS_REWRITTEN, &t, 0, &m);
		CHECK_VIOLATION(v, "ifindex 0");

		v = gmtp_mock_violations();
		memset(&t, 0, sizeof(t));
		(void)run_custom(&tp, 77, &t, 0, &m);    /* not a verdict */
		CHECK_VIOLATION(v, "unknown hook verdict");

		m.valid = GMTP_HAL_HM_V_TTL | GMTP_HAL_HM_V_L2;
	}

	/* H3: deliver of a borrowed packet to the socket is refused. */
	p = hook_pkt();
	v = gmtp_mock_violations();
	CHECK(run(&tp, HM_DELIVER_BORROWED, p, &m) == GMTP_HAL_PASS);
	CHECK_VIOLATION(v, "deliver of a borrowed");
	gmtp_mock_stack_free(p);

	/* H3: CONSUMED without take(). */
	p = hook_pkt();
	v = gmtp_mock_violations();
	CHECK(run(&tp, HM_CONSUME_NO_TAKE, p, &m) == GMTP_HAL_CONSUMED);
	CHECK_VIOLATION(v, "CONSUMED without take");
	gmtp_mock_stack_free(p);

	/* H3: take() then PASS. */
	p = hook_pkt();
	v = gmtp_mock_violations();
	(void)run(&tp, HM_TAKE_THEN_PASS, p, &m);
	CHECK_VIOLATION(v, "not CONSUMED");
	gmtp_mock_stack_free(p);

	/* H3: free and tx of a borrowed packet are refused. */
	p = hook_pkt();
	v = gmtp_mock_violations();
	CHECK(run(&tp, HM_FREE_BORROWED, p, &m) == GMTP_HAL_PASS);
	CHECK(gmtp_mock_violations() == v + 2);
	CHECK(strstr(gmtp_mock_last_violation(), "tx of a borrowed") != NULL);
	gmtp_mock_stack_free(p);                  /* still alive */

	/* P5/H4: no CB for a borrowed packet; a copy is owned, CB zero. */
	p = hook_pkt();
	v = gmtp_mock_violations();
	CHECK(run(&tp, HM_CB_BORROWED, p, &m) == GMTP_HAL_PASS);
	CHECK(H.cb_seen == NULL);
	CHECK_VIOLATION(v, "H4");
	CHECK(H.kept != NULL && ((uint8_t *)gmtp_hal_pkt_cb(H.kept))[0] == 0);
	gmtp_hal_pkt_free(H.kept);
	gmtp_mock_stack_free(p);

	/* H3: using a packet after PASS (stale pointer). */
	p = hook_pkt();
	v = gmtp_mock_violations();
	CHECK(run(&tp, HM_KEEP_COPY, p, &m) == GMTP_HAL_PASS);
	CHECK(gmtp_mock_violations() == v);
	(void)gmtp_hal_pkt_len(H.kept);
	CHECK_VIOLATION(v, "returned to the stack");
	gmtp_mock_stack_free(p);

	/* Context: [sleepable] hook_register from a hook. */
	p = hook_pkt();
	v = gmtp_mock_violations();
	CHECK(run(&tp, HM_SLEEPY, p, &m) == GMTP_HAL_PASS);
	CHECK_VIOLATION(v, "hook_register");
	gmtp_mock_stack_free(p);
	ops->hook_unregister(&tp, test_hook, &H);  /* the one it added */

	/* H1: unregister from a hook is a violation. */
	p = hook_pkt();
	v = gmtp_mock_violations();
	CHECK(run(&tp, HM_UNREGISTER, p, &m) == GMTP_HAL_PASS);
	CHECK(gmtp_mock_violations() == v + 2);    /* H1 + context */
	gmtp_mock_stack_free(p);

	/* H1: after unregister returns, the hook is never called again. */
	CHECK(tp.nhooks == 0);
	H.calls = 0;
	p = hook_pkt();
	CHECK(run(&tp, HM_DROP, p, &m) == GMTP_HAL_PASS && H.calls == 0);
	gmtp_mock_stack_free(p);

	/* take() outside a hook. */
	p = hook_pkt();
	v = gmtp_mock_violations();
	CHECK(gmtp_hal_pkt_take(p) == GMTP_EINVAL);
	CHECK_VIOLATION(v, "take()");
	gmtp_hal_pkt_free(p);
	CHECK(gmtp_mock_live_allocs() == 0);
}

/* ---------------------------------------------------------------- */
/* Misuse of destroy, lock and free is flagged (ADR 6.14).            */
static gmtp_hal_timer_t *self_destroy_timer;
static gmtp_hal_work_t *self_destroy_work;

static void timer_destroys_self(gmtp_hal_timer_t *t, void *arg)
{
	(void)arg;
	gmtp_hal_timer_destroy(t);
	self_destroy_timer = t;
}

static void work_destroys_self(gmtp_hal_work_t *w, void *arg)
{
	(void)arg;
	gmtp_hal_work_destroy(w);
	self_destroy_work = w;
}

static void test_misuse(void)
{
	gmtp_hal_timer_t t, t2;
	gmtp_hal_work_t w, w2;
	gmtp_hal_lock_t l, l2;
	gmtp_hal_cache_t *c;
	uint8_t *raw;
	void *obj;
	unsigned int v;

	gmtp_mock_reset();

	/* timer_arm on a timer that was never initialised. */
	memset(&t, 0, sizeof(t));
	gmtp_hal_timer_arm(&t, 1);
	CHECK_VIOLATION(0, "uninitialised timer");
	CHECK(gmtp_mock_timers_pending() == 0);

	/* timer_destroy of a pending timer. */
	CHECK(gmtp_hal_timer_init(&t, record_cb, NULL) == 0);
	gmtp_hal_timer_arm(&t, MS(5));
	v = gmtp_mock_violations();
	gmtp_hal_timer_destroy(&t);
	CHECK_VIOLATION(v, "pending timer");

	/* timer_destroy from the timer's own callback. */
	CHECK(gmtp_hal_timer_init(&t2, timer_destroys_self, NULL) == 0);
	gmtp_hal_timer_arm(&t2, 1);
	v = gmtp_mock_violations();
	gmtp_mock_advance_ns(1);
	CHECK_VIOLATION(v, "own callback");
	CHECK(self_destroy_timer == &t2);

	/* work_destroy of queued work. */
	CHECK(gmtp_hal_work_init(&w, work_fn_unused, NULL) == 0);
	CHECK(gmtp_hal_work_queue(&w));
	v = gmtp_mock_violations();
	gmtp_hal_work_destroy(&w);
	CHECK_VIOLATION(v, "queued work");

	/* work_destroy from the work's own callback. */
	CHECK(gmtp_hal_work_init(&w2, work_destroys_self, NULL) == 0);
	CHECK(gmtp_hal_work_queue(&w2));
	v = gmtp_mock_violations();
	CHECK(gmtp_mock_run_work() == 1);
	CHECK_VIOLATION(v, "own callback");
	CHECK(self_destroy_work == &w2);

	/* cache_destroy with live objects (the object is freed directly:
	 * the cache is gone). */
	c = gmtp_hal_cache_create("live", 16);
	CHECK(c != NULL);
	obj = gmtp_hal_cache_alloc(c, 0);
	CHECK(obj != NULL);
	v = gmtp_mock_violations();
	gmtp_hal_cache_destroy(c);
	CHECK_VIOLATION(v, "live objects");
	gmtp_hal_free(obj);
	CHECK(gmtp_mock_live_allocs() == 0);

	/* Locks: unlock of a free lock, lock of an uninitialised lock,
	 * destroy of a held lock. */
	CHECK(gmtp_hal_lock_init(&l) == 0);
	v = gmtp_mock_violations();
	gmtp_hal_unlock(&l);
	CHECK_VIOLATION(v, "not held");
	memset(&l2, 0, sizeof(l2));
	v = gmtp_mock_violations();
	gmtp_hal_lock(&l2);
	CHECK_VIOLATION(v, "uninitialised lock");
	CHECK(gmtp_mock_locks_held() == 0);
	gmtp_hal_lock(&l);
	v = gmtp_mock_violations();
	gmtp_hal_lock_destroy(&l);
	CHECK_VIOLATION(v, "held lock");

	/* gmtp_hal_free of memory that did not come from gmtp_hal_alloc
	 * (zeroed, so the header word before it is not the magic value). */
	raw = calloc(1, 256);
	CHECK(raw != NULL);
	v = gmtp_mock_violations();
	gmtp_hal_free(raw + 128);
	CHECK_VIOLATION(v, "not from gmtp_hal_alloc");
	free(raw);
}

/* ---------------------------------------------------------------- */
static void test_sock_upcalls(void)
{
	struct gmtp_mock_sock s = { .rcvbuf_limit = 10 };
	const struct gmtp_hal_sock_ops *ops = &gmtp_mock_sock_ops;
	gmtp_hal_lock_t l;

	gmtp_mock_reset();
	CHECK(ops->version == GMTP_HAL_VERSION && ops->size == sizeof(*ops));
	s.busy = true;
	CHECK(ops->enter(&s) == GMTP_EBUSY);      /* S2 */
	s.busy = false;
	CHECK(ops->enter(&s) == 0);
	CHECK(ops->deliver(&s, gmtp_hal_pkt_alloc(0, 8, 0)) == 0);
	CHECK(ops->deliver(&s, gmtp_hal_pkt_alloc(0, 8, 0)) == GMTP_ENOBUFS);
	ops->readable(&s);
	ops->writable(&s);
	ops->state_change(&s, GMTP_HAL_SK_OPEN);
	ops->error(&s, GMTP_ECONNRESET);
	ops->exit(&s);
	CHECK(s.delivered == 1 && s.readable == 1 && s.writable == 1);
	CHECK(s.last_state == GMTP_HAL_SK_OPEN && s.state_changes == 1);
	CHECK(s.errors == 1 && s.last_error == GMTP_ECONNRESET);
	CHECK(gmtp_mock_violations() == 0);

	ops->readable(&s);                        /* S3: outside enter() */
	CHECK_VIOLATION(0, "S3");
	ops->writable(&s);
	CHECK_VIOLATION(1, "S3");
	CHECK(ops->enter(&s) == 0);
	ops->error(&s, 5);                        /* not a gmtp_err */
	CHECK_VIOLATION(2, "gmtp_err");
	ops->state_change(&s, (enum gmtp_hal_sock_state)99); /* not a state */
	CHECK_VIOLATION(3, "sock_state");
	(void)ops->enter(&s);                     /* S1: nested */
	CHECK_VIOLATION(4, "S1");
	ops->exit(&s);
	ops->exit(&s);                            /* exit without enter */
	CHECK_VIOLATION(5, "exit()");

	gmtp_hal_lock_init(&l);
	gmtp_hal_lock(&l);
	(void)ops->enter(&s);                     /* L3: lock order */
	CHECK_VIOLATION(6, "L3");
	ops->readable(&s);                        /* L2/S3: upcall under lock */
	CHECK_VIOLATION(7, "L2/S3");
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
	test_atomic_context();
	test_work_rng_identity();
	test_log_assert();
	test_packets();
	test_checksum();
	test_transport();
	test_hooks();
	test_misuse();
	test_sock_upcalls();
	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}
	printf("test_hal_mock: all checks passed\n");
	return 0;
}
