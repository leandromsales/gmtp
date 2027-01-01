// SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
/*
 * gmtp_hal_mock.c - reference mock of the GMTP HAL (hosted C11).
 *
 * Single-threaded and deterministic. Not a production adapter: it exists
 * so that core/ unit tests (#67) run identically on every host and CI
 * runner, and so that the HAL contract has an executable reading.
 */
#include "gmtp_hal_mock.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Global state                                                        */
/* ------------------------------------------------------------------ */
struct mock_timer {
	uint32_t magic;
	bool armed;
	bool running;
	gmtp_hal_timer_fn fn;
	void *arg;
	uint64_t expires;
	uint64_t arm_seq;
	struct mock_timer *next; /* list of initialised timers */
	gmtp_hal_timer_t *self;
};

struct mock_lock {
	uint32_t magic;
	bool held;
};

struct mock_work {
	uint32_t magic;
	bool queued;
	gmtp_hal_work_fn fn;
	void *arg;
	struct mock_work *next_all;
	gmtp_hal_work_t *self;
};

#define MOCK_TIMER_MAGIC 0x544d5231u /* "TMR1" */
#define MOCK_LOCK_MAGIC  0x4c434b31u /* "LCK1" */
#define MOCK_WORK_MAGIC  0x574b5231u /* "WKR1" */
#define MOCK_ALLOC_MAGIC 0x414c4f43u /* "ALOC" */

GMTP_HAL_STATIC_ASSERT(sizeof(struct mock_timer) <= sizeof(gmtp_hal_timer_t),
		       "mock timer must fit gmtp_hal_timer_t");
GMTP_HAL_STATIC_ASSERT(sizeof(struct mock_lock) <= sizeof(gmtp_hal_lock_t),
		       "mock lock must fit gmtp_hal_lock_t");
GMTP_HAL_STATIC_ASSERT(sizeof(struct mock_work) <= sizeof(gmtp_hal_work_t),
		       "mock work must fit gmtp_hal_work_t");

static struct {
	uint64_t now_ns;
	uint64_t arm_seq;
	uint64_t rng;
	uint32_t caps;
	uint8_t node_id[GMTP_HAL_NODE_ID_LEN];
	struct mock_timer *timers;
	struct mock_work *works;
	struct mock_work *cur_work;     /* work callback running, if any */
	unsigned int locks_held;
	unsigned int atomic_depth;
	gmtp_hal_pkt_t *hook_pkt;       /* packet borrowed by a hook */
	bool hook_taken;
	bool in_hook;
	size_t live_allocs;
	size_t live_bytes;
	unsigned int fail_nth;
	unsigned int violations;
	char last_violation[160];
	unsigned int asserts;
	unsigned int log_count[4];
	char last_log[256];
} M;

#define MOCK_DEFAULT_SEED 0x9e3779b97f4a7c15ull

static void violation(const char *what)
{
	M.violations++;
	snprintf(M.last_violation, sizeof(M.last_violation), "%s", what);
}

/*
 * A [sleepable] HAL call while a HAL lock is held (L2) or from [atomic]
 * context (timer callback, hook, gmtp_mock_enter_atomic()) is a
 * violation.
 */
static void check_sleepable(const char *fn)
{
	char buf[120];

	if (M.locks_held) {
		snprintf(buf, sizeof(buf), "L2: %s called with a HAL lock held",
			 fn);
		violation(buf);
	}
	if (M.atomic_depth) {
		snprintf(buf, sizeof(buf),
			 "context: [sleepable] %s called in [atomic] context",
			 fn);
		violation(buf);
	}
}

void gmtp_mock_reset(void)
{
	memset(&M, 0, sizeof(M));
	M.rng = MOCK_DEFAULT_SEED;
	M.caps = GMTP_HAL_CAP_SLEEPABLE | GMTP_HAL_CAP_OBJ_CACHE;
	for (unsigned int i = 0; i < GMTP_HAL_NODE_ID_LEN; i++)
		M.node_id[i] = (uint8_t)i;
}

void gmtp_mock_seed(uint64_t seed)
{
	M.rng = seed ? seed : MOCK_DEFAULT_SEED;
}

void gmtp_mock_set_caps(uint32_t caps) { M.caps = caps; }

void gmtp_mock_set_node_id(const uint8_t id[GMTP_HAL_NODE_ID_LEN])
{
	memcpy(M.node_id, id, GMTP_HAL_NODE_ID_LEN);
}

unsigned int gmtp_mock_violations(void) { return M.violations; }
const char *gmtp_mock_last_violation(void) { return M.last_violation; }
unsigned int gmtp_mock_asserts(void) { return M.asserts; }
unsigned int gmtp_mock_locks_held(void) { return M.locks_held; }

void gmtp_mock_enter_atomic(void) { M.atomic_depth++; }

void gmtp_mock_exit_atomic(void)
{
	if (!M.atomic_depth) {
		violation("gmtp_mock_exit_atomic without enter");
		return;
	}
	M.atomic_depth--;
}

unsigned int gmtp_mock_atomic_depth(void) { return M.atomic_depth; }

/* ------------------------------------------------------------------ */
/* Version, capabilities, clock                                        */
/* ------------------------------------------------------------------ */
uint32_t gmtp_hal_version(void) { return GMTP_HAL_VERSION; }
uint32_t gmtp_hal_caps(void) { return M.caps; }
uint64_t gmtp_hal_now_ns(void) { return M.now_ns; }
uint32_t gmtp_hal_now_ms32(void) { return (uint32_t)(M.now_ns / 1000000u); }
uint64_t gmtp_mock_now_ns(void) { return M.now_ns; }

uint64_t gmtp_hal_div64_u64(uint64_t a, uint64_t b)
{
	if (b == 0) {
		violation("div64: division by zero");
		return 0;
	}
	return a / b;
}

static uint64_t sat_add(uint64_t a, uint64_t b)
{
	return b > UINT64_MAX - a ? UINT64_MAX : a + b;
}

/* ------------------------------------------------------------------ */
/* Timers                                                              */
/* ------------------------------------------------------------------ */
static struct mock_timer *mt(const gmtp_hal_timer_t *t)
{
	return (struct mock_timer *)(void *)t->opaque;
}

static bool timer_listed(const struct mock_timer *m)
{
	for (const struct mock_timer *it = M.timers; it; it = it->next)
		if (it == m)
			return true;
	return false;
}

int gmtp_hal_timer_init(gmtp_hal_timer_t *timer, gmtp_hal_timer_fn fn,
			void *arg)
{
	struct mock_timer *m = mt(timer);

	if (m->magic == MOCK_TIMER_MAGIC && timer_listed(m)) {
		violation("T6: timer_init on an initialised timer");
		return GMTP_EINVAL;     /* list left intact */
	}
	memset(timer, 0, sizeof(*timer));
	m->magic = MOCK_TIMER_MAGIC;
	m->fn = fn;
	m->arg = arg;
	m->self = timer;
	m->next = M.timers;
	M.timers = m;
	return GMTP_OK;
}

void gmtp_hal_timer_arm(gmtp_hal_timer_t *timer, uint64_t delay_ns)
{
	struct mock_timer *m = mt(timer);

	if (m->magic != MOCK_TIMER_MAGIC) {
		violation("timer_arm on an uninitialised timer");
		return;
	}
	m->armed = true;
	m->expires = sat_add(M.now_ns, delay_ns);   /* T5: saturate */
	m->arm_seq = ++M.arm_seq;
}

bool gmtp_hal_timer_cancel(gmtp_hal_timer_t *timer)
{
	struct mock_timer *m = mt(timer);
	bool was = m->armed;

	m->armed = false;
	return was;
}

void gmtp_hal_timer_cancel_sync(gmtp_hal_timer_t *timer)
{
	struct mock_timer *m = mt(timer);

	if (m->running)
		violation("T4: timer_cancel_sync from the timer's own callback");
	else
		check_sleepable("gmtp_hal_timer_cancel_sync");
	m->armed = false;
}

bool gmtp_hal_timer_pending(const gmtp_hal_timer_t *timer)
{
	return mt(timer)->armed;
}

void gmtp_hal_timer_destroy(gmtp_hal_timer_t *timer)
{
	struct mock_timer *m = mt(timer), **pp;

	if (m->armed)
		violation("timer_destroy on a pending timer");
	if (m->running)
		violation("timer_destroy from the timer's own callback");
	for (pp = &M.timers; *pp; pp = &(*pp)->next) {
		if (*pp == m) {
			*pp = m->next;
			break;
		}
	}
	m->magic = 0;
}

unsigned int gmtp_mock_timers_pending(void)
{
	unsigned int n = 0;

	for (struct mock_timer *m = M.timers; m; m = m->next)
		n += m->armed ? 1u : 0u;
	return n;
}

void gmtp_mock_advance_ns(uint64_t delta_ns)
{
	uint64_t target = sat_add(M.now_ns, delta_ns);

	for (;;) {
		struct mock_timer *best = NULL;

		for (struct mock_timer *m = M.timers; m; m = m->next) {
			if (!m->armed || m->expires > target)
				continue;
			if (!best || m->expires < best->expires ||
			    (m->expires == best->expires &&
			     m->arm_seq < best->arm_seq))
				best = m;
		}
		if (!best)
			break;
		M.now_ns = best->expires;   /* T5: never early */
		best->armed = false;
		best->running = true;
		M.atomic_depth++;           /* T2: callbacks are [atomic] */
		best->fn(best->self, best->arg);
		M.atomic_depth--;
		best->running = false;
	}
	M.now_ns = target;
}

/* ------------------------------------------------------------------ */
/* Memory                                                              */
/* ------------------------------------------------------------------ */
union mock_hdr {
	struct {
		uint32_t magic;
		size_t size;
	} h;
	/* MSVC's C11 library does not define max_align_t. */
	long long align_ll;
	long double align_ld;
	void *align_p;
};

void *gmtp_hal_alloc(size_t size, unsigned int flags)
{
	union mock_hdr *hdr;

	if (flags & GMTP_HAL_ALLOC_MAY_SLEEP)
		check_sleepable("gmtp_hal_alloc(MAY_SLEEP)");
	if (M.fail_nth && --M.fail_nth == 0)
		return NULL;
	if (size > SIZE_MAX - sizeof(*hdr))
		return NULL;
	hdr = malloc(sizeof(*hdr) + size);
	if (!hdr)
		return NULL;
	hdr->h.magic = MOCK_ALLOC_MAGIC;
	hdr->h.size = size;
	if (flags & GMTP_HAL_ALLOC_ZERO)
		memset(hdr + 1, 0, size);
	else
		memset(hdr + 1, 0xa5, size); /* expose missing initialisation */
	M.live_allocs++;
	M.live_bytes += size;
	return hdr + 1;
}

void gmtp_hal_free(void *ptr)
{
	union mock_hdr *hdr;

	if (!ptr)
		return;
	hdr = (union mock_hdr *)ptr - 1;
	if (hdr->h.magic != MOCK_ALLOC_MAGIC) {
		violation("gmtp_hal_free of a pointer not from gmtp_hal_alloc");
		return;
	}
	hdr->h.magic = 0;
	M.live_allocs--;
	M.live_bytes -= hdr->h.size;
	free(hdr);
}

size_t gmtp_mock_live_allocs(void) { return M.live_allocs; }
size_t gmtp_mock_live_bytes(void) { return M.live_bytes; }
void gmtp_mock_fail_alloc_nth(unsigned int n) { M.fail_nth = n; }

struct gmtp_hal_cache {
	char name[32];
	size_t obj_size;
	size_t live;
};

gmtp_hal_cache_t *gmtp_hal_cache_create(const char *name, size_t obj_size)
{
	gmtp_hal_cache_t *c;

	check_sleepable("gmtp_hal_cache_create");
	c = gmtp_hal_alloc(sizeof(*c), GMTP_HAL_ALLOC_ZERO);
	if (!c)
		return NULL;
	snprintf(c->name, sizeof(c->name), "%s", name ? name : "");
	c->obj_size = obj_size;
	return c;
}

void gmtp_hal_cache_destroy(gmtp_hal_cache_t *cache)
{
	if (!cache)
		return;
	check_sleepable("gmtp_hal_cache_destroy");
	if (cache->live)
		violation("cache_destroy with live objects");
	gmtp_hal_free(cache);
}

void *gmtp_hal_cache_alloc(gmtp_hal_cache_t *cache, unsigned int flags)
{
	void *p = gmtp_hal_alloc(cache->obj_size, flags);

	if (p)
		cache->live++;
	return p;
}

void gmtp_hal_cache_free(gmtp_hal_cache_t *cache, void *obj)
{
	if (!obj)
		return;
	cache->live--;
	gmtp_hal_free(obj);
}

/* ------------------------------------------------------------------ */
/* Locks and atomics                                                   */
/* ------------------------------------------------------------------ */
static struct mock_lock *ml(gmtp_hal_lock_t *l)
{
	return (struct mock_lock *)(void *)l->opaque;
}

int gmtp_hal_lock_init(gmtp_hal_lock_t *lock)
{
	memset(lock, 0, sizeof(*lock));
	ml(lock)->magic = MOCK_LOCK_MAGIC;
	return GMTP_OK;
}

void gmtp_hal_lock_destroy(gmtp_hal_lock_t *lock)
{
	if (ml(lock)->held)
		violation("lock_destroy on a held lock");
	ml(lock)->magic = 0;
}

void gmtp_hal_lock(gmtp_hal_lock_t *lock)
{
	struct mock_lock *m = ml(lock);

	if (m->magic != MOCK_LOCK_MAGIC) {
		violation("lock on an uninitialised lock");
		return;
	}
	if (m->held) {
		violation("L1: recursive lock (would deadlock)");
		return;
	}
	m->held = true;
	M.locks_held++;
}

void gmtp_hal_unlock(gmtp_hal_lock_t *lock)
{
	struct mock_lock *m = ml(lock);

	if (!m->held) {
		violation("unlock of a lock that is not held");
		return;
	}
	m->held = false;
	M.locks_held--;
}

uint32_t gmtp_hal_atomic32_load(const gmtp_hal_atomic32_t *a)
{
	return a->value;
}

void gmtp_hal_atomic32_store(gmtp_hal_atomic32_t *a, uint32_t v)
{
	a->value = v;
}

uint32_t gmtp_hal_atomic32_add(gmtp_hal_atomic32_t *a, uint32_t delta)
{
	a->value += delta;
	return a->value;
}

bool gmtp_hal_atomic32_cas(gmtp_hal_atomic32_t *a, uint32_t expected,
			   uint32_t desired)
{
	if (a->value != expected)
		return false;
	a->value = desired;
	return true;
}

/* ------------------------------------------------------------------ */
/* Deferred work                                                       */
/* ------------------------------------------------------------------ */
static struct mock_work *mw(gmtp_hal_work_t *w)
{
	return (struct mock_work *)(void *)w->opaque;
}

static bool work_listed(const struct mock_work *m)
{
	for (const struct mock_work *it = M.works; it; it = it->next_all)
		if (it == m)
			return true;
	return false;
}

int gmtp_hal_work_init(gmtp_hal_work_t *work, gmtp_hal_work_fn fn, void *arg)
{
	struct mock_work *m = mw(work);

	if (m->magic == MOCK_WORK_MAGIC && work_listed(m)) {
		violation("T6: work_init on an initialised work item");
		return GMTP_EINVAL;
	}
	memset(work, 0, sizeof(*work));
	m->magic = MOCK_WORK_MAGIC;
	m->fn = fn;
	m->arg = arg;
	m->self = work;
	m->next_all = M.works;
	M.works = m;
	return GMTP_OK;
}

bool gmtp_hal_work_queue(gmtp_hal_work_t *work)
{
	struct mock_work *m = mw(work);

	if (m->queued)
		return false;
	m->queued = true;
	return true;
}

void gmtp_hal_work_cancel_sync(gmtp_hal_work_t *work)
{
	struct mock_work *m = mw(work);

	if (M.cur_work == m)
		violation("W2: work_cancel_sync from the work's own callback");
	check_sleepable("gmtp_hal_work_cancel_sync");
	m->queued = false;
}

void gmtp_hal_work_destroy(gmtp_hal_work_t *work)
{
	struct mock_work *m = mw(work), **pp;

	if (m->queued)
		violation("work_destroy on queued work");
	if (M.cur_work == m)
		violation("work_destroy from the work's own callback");
	for (pp = &M.works; *pp; pp = &(*pp)->next_all) {
		if (*pp == m) {
			*pp = m->next_all;
			break;
		}
	}
	m->magic = 0;
}

unsigned int gmtp_mock_run_work(void)
{
	unsigned int ran = 0;
	bool again = true;

	while (again) {
		again = false;
		for (struct mock_work *m = M.works; m; m = m->next_all) {
			if (!m->queued)
				continue;
			m->queued = false;
			M.cur_work = m;
			m->fn(m->self, m->arg); /* W1: [sleepable] context */
			M.cur_work = NULL;
			ran++;
			again = true;
			break; /* list may have changed */
		}
	}
	return ran;
}

/* ------------------------------------------------------------------ */
/* Randomness and identity                                             */
/* ------------------------------------------------------------------ */
static void mock_ensure_ready(void)
{
	/* BSS starts at zero if nobody called gmtp_mock_reset() (e.g. libgmtp). */
	if (M.rng == 0)
		M.rng = MOCK_DEFAULT_SEED;
	if (M.caps == 0)
		M.caps = GMTP_HAL_CAP_SLEEPABLE | GMTP_HAL_CAP_OBJ_CACHE;
}

static uint64_t rng_next(void)
{
	/* xorshift64* (deterministic; NOT cryptographic, tests only) */
	mock_ensure_ready();
	M.rng ^= M.rng >> 12;
	M.rng ^= M.rng << 25;
	M.rng ^= M.rng >> 27;
	return M.rng * 0x2545f4914f6cdd1dull;
}

void gmtp_hal_random_bytes(void *buf, size_t len)
{
	uint8_t *p = buf;

	while (len) {
		uint64_t r = rng_next();
		for (unsigned int i = 0; i < 8 && len; i++, len--) {
			*p++ = (uint8_t)r;
			r >>= 8;
		}
	}
}

uint32_t gmtp_hal_initial_seq(const struct gmtp_hal_addr *local,
			      uint16_t local_port,
			      const struct gmtp_hal_addr *remote,
			      uint16_t remote_port)
{
	(void)local;
	(void)local_port;
	(void)remote;
	(void)remote_port;
	return (uint32_t)rng_next();
}

int gmtp_hal_node_id(uint8_t out[GMTP_HAL_NODE_ID_LEN])
{
	check_sleepable("gmtp_hal_node_id");
	memcpy(out, M.node_id, GMTP_HAL_NODE_ID_LEN);
	return GMTP_OK;
}

/* ------------------------------------------------------------------ */
/* Logging and assertions                                              */
/* ------------------------------------------------------------------ */
void gmtp_hal_log(enum gmtp_hal_log_level level, const char *fmt, ...)
{
	va_list ap;

	if ((unsigned int)level < 4)
		M.log_count[level]++;
	va_start(ap, fmt);
	vsnprintf(M.last_log, sizeof(M.last_log), fmt, ap);
	va_end(ap);
}

unsigned int gmtp_mock_log_count(enum gmtp_hal_log_level level)
{
	return (unsigned int)level < 4 ? M.log_count[level] : 0;
}

const char *gmtp_mock_last_log(void) { return M.last_log; }

void gmtp_hal_assert_fail(const char *expr, const char *file, int line)
{
	char buf[160];

	M.asserts++;
	snprintf(buf, sizeof(buf), "assert %s at %s:%d", expr, file, line);
	violation(buf);
}

/* ------------------------------------------------------------------ */
/* Packet buffers (contiguous)                                         */
/* ------------------------------------------------------------------ */
struct mock_buf {
	unsigned int refs;
	size_t cap;
	uint8_t data[];
};

struct gmtp_hal_pkt {
	struct mock_buf *buf;
	size_t head;   /* offset of the data position in buf->data */
	size_t len;
	bool stack;    /* returned to the stack by a hook (H3) */
	uint8_t cb[GMTP_HAL_PKT_CB_SIZE];
};

static bool borrowed(const gmtp_hal_pkt_t *pkt)
{
	return M.in_hook && pkt == M.hook_pkt && !M.hook_taken;
}

/* H3: the core touched a packet the stack owns again. */
static void use(const gmtp_hal_pkt_t *pkt, const char *op)
{
	char b[112];

	if (pkt && pkt->stack) {
		snprintf(b, sizeof(b),
			 "H3: %s on a packet returned to the stack", op);
		violation(b);
	}
}

static bool writable(gmtp_hal_pkt_t *pkt, const char *op)
{
	if (pkt->buf->refs > 1) {
		char b[96];
		snprintf(b, sizeof(b), "P3: %s on a shared (cloned) packet", op);
		violation(b);
		return false;
	}
	return true;
}

static struct mock_buf *buf_alloc(size_t cap, unsigned int flags)
{
	struct mock_buf *b;

	if (cap > SIZE_MAX - sizeof(*b))
		return NULL;
	b = gmtp_hal_alloc(sizeof(*b) + cap, flags | GMTP_HAL_ALLOC_ZERO);
	if (!b)
		return NULL;
	b->refs = 1;
	b->cap = cap;
	return b;
}

gmtp_hal_pkt_t *gmtp_hal_pkt_alloc(size_t headroom, size_t len,
				   unsigned int flags)
{
	gmtp_hal_pkt_t *pkt;

	if (headroom > SIZE_MAX - len)
		return NULL;            /* headroom + len overflows */
	pkt = gmtp_hal_alloc(sizeof(*pkt), flags | GMTP_HAL_ALLOC_ZERO);
	if (!pkt)
		return NULL;
	pkt->buf = buf_alloc(headroom + len, flags);
	if (!pkt->buf) {
		gmtp_hal_free(pkt);
		return NULL;
	}
	pkt->head = headroom;
	pkt->len = len;
	return pkt;
}

static void pkt_release(gmtp_hal_pkt_t *pkt)
{
	if (--pkt->buf->refs == 0)
		gmtp_hal_free(pkt->buf);
	gmtp_hal_free(pkt);
}

void gmtp_hal_pkt_free(gmtp_hal_pkt_t *pkt)
{
	if (!pkt)
		return;
	use(pkt, "free");
	if (borrowed(pkt)) {
		violation("H3: free of a borrowed packet without take()");
		return;                 /* the adapter still owns it */
	}
	if (pkt->stack)
		return;                 /* the stack frees it */
	pkt_release(pkt);
}

gmtp_hal_pkt_t *gmtp_hal_pkt_clone(gmtp_hal_pkt_t *pkt, unsigned int flags)
{
	gmtp_hal_pkt_t *c;

	use(pkt, "clone");
	c = gmtp_hal_alloc(sizeof(*c), flags);
	if (!c)
		return NULL;
	*c = *pkt;
	c->stack = false;
	if (borrowed(pkt))
		memset(c->cb, 0, sizeof(c->cb));  /* P5 */
	pkt->buf->refs++;
	return c;
}

gmtp_hal_pkt_t *gmtp_hal_pkt_copy(const gmtp_hal_pkt_t *pkt,
				  unsigned int flags)
{
	gmtp_hal_pkt_t *c;

	use(pkt, "copy");
	c = gmtp_hal_pkt_alloc(pkt->head, pkt->buf->cap - pkt->head, flags);
	if (!c)
		return NULL;
	memcpy(c->buf->data, pkt->buf->data, pkt->buf->cap);
	c->len = pkt->len;
	if (!borrowed(pkt))
		memcpy(c->cb, pkt->cb, sizeof(c->cb));  /* P5 */
	return c;
}

uint8_t *gmtp_hal_pkt_make_writable(gmtp_hal_pkt_t *pkt, size_t n,
				    unsigned int flags)
{
	struct mock_buf *nb;

	use(pkt, "make_writable");
	if (n > pkt->len)
		return NULL;
	if (pkt->buf->refs > 1) {
		/* Unshare the whole buffer (stricter than needed). */
		nb = buf_alloc(pkt->buf->cap, flags);
		if (!nb)
			return NULL;    /* packet unchanged */
		memcpy(nb->data, pkt->buf->data, pkt->buf->cap);
		pkt->buf->refs--;
		pkt->buf = nb;
	}
	return pkt->buf->data + pkt->head;
}

int gmtp_hal_pkt_take(gmtp_hal_pkt_t *pkt)
{
	if (!M.in_hook || pkt != M.hook_pkt || M.hook_taken) {
		violation("H3: take() outside a hook or on another packet");
		return GMTP_EINVAL;
	}
	M.hook_taken = true;
	memset(pkt->cb, 0, sizeof(pkt->cb));
	return GMTP_OK;
}

size_t gmtp_hal_pkt_len(const gmtp_hal_pkt_t *pkt)
{
	use(pkt, "len");
	return pkt->len;
}

size_t gmtp_hal_pkt_headroom(const gmtp_hal_pkt_t *pkt)
{
	use(pkt, "headroom");
	return pkt->head;
}

size_t gmtp_hal_pkt_tailroom(const gmtp_hal_pkt_t *pkt)
{
	use(pkt, "tailroom");
	return pkt->buf->cap - pkt->head - pkt->len;
}

uint8_t *gmtp_hal_pkt_contig(gmtp_hal_pkt_t *pkt, size_t n)
{
	use(pkt, "contig");
	return n <= pkt->len ? pkt->buf->data + pkt->head : NULL;
}

uint8_t *gmtp_hal_pkt_push(gmtp_hal_pkt_t *pkt, size_t n)
{
	use(pkt, "push");
	if (!writable(pkt, "push") || n > pkt->head)
		return NULL;          /* P3, P4 */
	pkt->head -= n;
	pkt->len += n;
	return pkt->buf->data + pkt->head;
}

uint8_t *gmtp_hal_pkt_pull(gmtp_hal_pkt_t *pkt, size_t n)
{
	use(pkt, "pull");
	if (n > pkt->len)
		return NULL;
	pkt->head += n;
	pkt->len -= n;
	return pkt->buf->data + pkt->head;
}

uint8_t *gmtp_hal_pkt_put(gmtp_hal_pkt_t *pkt, size_t n)
{
	uint8_t *tail;

	use(pkt, "put");
	if (!writable(pkt, "put") || n > gmtp_hal_pkt_tailroom(pkt))
		return NULL;          /* P3, P4 */
	tail = pkt->buf->data + pkt->head + pkt->len;
	pkt->len += n;
	return tail;
}

int gmtp_hal_pkt_trim(gmtp_hal_pkt_t *pkt, size_t len)
{
	use(pkt, "trim");
	if (len > pkt->len)
		return GMTP_EINVAL;
	pkt->len = len;
	return GMTP_OK;
}

int gmtp_hal_pkt_copy_out(const gmtp_hal_pkt_t *pkt, size_t offset,
			  void *dst, size_t len)
{
	use(pkt, "copy_out");
	if (offset > pkt->len || len > pkt->len - offset)
		return GMTP_EINVAL;
	memcpy(dst, pkt->buf->data + pkt->head + offset, len);
	return GMTP_OK;
}

int gmtp_hal_pkt_copy_in(gmtp_hal_pkt_t *pkt, size_t offset,
			 const void *src, size_t len)
{
	use(pkt, "copy_in");
	if (!writable(pkt, "copy_in"))
		return GMTP_EINVAL;
	if (offset > pkt->len || len > pkt->len - offset)
		return GMTP_EINVAL;
	memcpy(pkt->buf->data + pkt->head + offset, src, len);
	return GMTP_OK;
}

void *gmtp_hal_pkt_cb(gmtp_hal_pkt_t *pkt)
{
	use(pkt, "cb");
	if (borrowed(pkt)) {
		violation("P5/H4: cb of a borrowed packet");
		return NULL;
	}
	return pkt->cb;
}

/* C2: bit 32 of the partial sum says the next byte is at an odd position. */
static gmtp_hal_csum_t csum_bytes(const uint8_t *p, size_t len,
				  gmtp_hal_csum_t st)
{
	uint32_t sum = (uint32_t)st;
	bool odd = (st & GMTP_MOCK_CSUM_ODD) != 0;

	for (size_t i = 0; i < len; i++) {
		uint32_t w = odd ? p[i] : (uint32_t)p[i] << 8;

		sum += w;
		if (sum < w)        /* end-around carry keeps the sum exact */
			sum++;
		odd = !odd;
	}
	return (odd ? GMTP_MOCK_CSUM_ODD : 0) | sum;
}

gmtp_hal_csum_t gmtp_hal_pkt_csum(const gmtp_hal_pkt_t *pkt, size_t offset,
				  size_t len, gmtp_hal_csum_t sum)
{
	use(pkt, "csum");
	if (offset > pkt->len || len > pkt->len - offset) {
		violation("pkt_csum out of bounds");
		return sum;
	}
	return csum_bytes(pkt->buf->data + pkt->head + offset, len, sum);
}

gmtp_hal_csum_t gmtp_hal_csum_buf(const void *buf, size_t len,
				  gmtp_hal_csum_t sum)
{
	return csum_bytes(buf, len, sum);
}

uint16_t gmtp_hal_csum_fold(gmtp_hal_csum_t st)
{
	uint32_t s = (uint32_t)st;

	while (s >> 16)
		s = (s & 0xffffu) + (s >> 16);
	return (uint16_t)s;
}

const uint8_t *gmtp_mock_pkt_data(const gmtp_hal_pkt_t *pkt, size_t *len)
{
	if (len)
		*len = pkt->len;
	return pkt->buf->data + pkt->head;
}

void gmtp_mock_stack_free(gmtp_hal_pkt_t *pkt)
{
	if (pkt)
		pkt_release(pkt);
}

/* ------------------------------------------------------------------ */
/* Mock transport                                                      */
/* ------------------------------------------------------------------ */
void gmtp_mock_tp_init(struct gmtp_mock_tp *tp)
{
	memset(tp, 0, sizeof(*tp));
	tp->headroom = 48; /* IPv4 20 + UDP 8 + room for an encapsulation */
	tp->route.src.family = GMTP_HAL_AF_INET4;
	tp->route.src.bytes[0] = 192;
	tp->route.src.bytes[1] = 0;
	tp->route.src.bytes[2] = 2;   /* 192.0.2.1, RFC 5737 TEST-NET-1 */
	tp->route.src.bytes[3] = 1;
	tp->route.ifindex = 1;
	tp->route.mtu = 1500;
	tp->caps = gmtp_mock_tp_ops.caps;
}

void gmtp_mock_tp_clear(struct gmtp_mock_tp *tp)
{
	for (unsigned int i = 0; i < tp->ntx; i++)
		gmtp_hal_pkt_free(tp->tx[i].pkt);
	tp->ntx = 0;
}

static size_t mock_tx_headroom(void *tp)
{
	return ((struct gmtp_mock_tp *)tp)->headroom;
}

static int mock_tx(void *vtp, gmtp_hal_pkt_t *pkt,
		   const struct gmtp_hal_tx_meta *meta)
{
	struct gmtp_mock_tp *tp = vtp;

	use(pkt, "tx");
	if (borrowed(pkt)) {
		violation("H3: tx of a borrowed packet without take()");
		return GMTP_EINVAL;     /* not consumed: adapter owns it */
	}
	if (meta->dir != GMTP_HAL_TX_DIR_ROUTE && !meta->ref_pkt)
		violation("tx: dir != ROUTE without ref_pkt");
	if ((meta->flags & GMTP_HAL_TX_F_L2_DST) &&
	    !(tp->caps & GMTP_HAL_TP_CAP_L2_REUSE))
		violation("tx: L2_DST without L2_REUSE");
	if ((meta->flags & GMTP_HAL_TX_F_L2_DST) &&
	    (meta->l2_len == 0 || meta->l2_len > GMTP_HAL_LLADDR_MAX))
		violation("tx: L2_DST with a bad address length");
	if (tp->tx_err || tp->ntx == GMTP_MOCK_TX_MAX) {
		gmtp_hal_pkt_free(pkt);   /* consumed on error too */
		return tp->tx_err ? tp->tx_err : GMTP_EAGAIN;
	}
	tp->tx[tp->ntx].pkt = pkt;
	tp->tx[tp->ntx].meta = *meta;
	tp->tx[tp->ntx].meta.ref_pkt = NULL; /* borrowed for the call only */
	tp->tx[tp->ntx].had_ref_pkt = meta->ref_pkt != NULL;
	tp->ntx++;
	return GMTP_OK;
}

static int mock_route_lookup(void *vtp, const struct gmtp_hal_addr *dst,
			     struct gmtp_hal_route *out)
{
	struct gmtp_mock_tp *tp = vtp;

	(void)dst;
	if (tp->route_err)
		return tp->route_err;
	*out = tp->route;
	return GMTP_OK;
}

static int mock_iface_addr(void *vtp, uint32_t ifindex, uint8_t family,
			   struct gmtp_hal_addr *out)
{
	struct gmtp_mock_tp *tp = vtp;

	if (ifindex != tp->route.ifindex || family != tp->route.src.family)
		return GMTP_EADDRNOTAVAIL;
	*out = tp->route.src;
	return GMTP_OK;
}

static int mock_mcast_join(void *vtp, const struct gmtp_hal_addr *group,
			   uint32_t ifindex)
{
	(void)group;
	(void)ifindex;
	check_sleepable("mcast_join");
	((struct gmtp_mock_tp *)vtp)->mcast_groups++;
	return GMTP_OK;
}

static int mock_mcast_leave(void *vtp, const struct gmtp_hal_addr *group,
			    uint32_t ifindex)
{
	struct gmtp_mock_tp *tp = vtp;

	(void)group;
	(void)ifindex;
	check_sleepable("mcast_leave");
	if (!tp->mcast_groups)
		return GMTP_ENOENT;
	tp->mcast_groups--;
	return GMTP_OK;
}

static int mock_hook_register(void *vtp, uint32_t mask, gmtp_hal_hook_fn fn,
			      void *arg)
{
	struct gmtp_mock_tp *tp = vtp;

	check_sleepable("hook_register");
	if (tp->nhooks == GMTP_MOCK_HOOK_MAX)
		return GMTP_ENOMEM;
	tp->hooks[tp->nhooks].mask = mask;
	tp->hooks[tp->nhooks].fn = fn;
	tp->hooks[tp->nhooks].arg = arg;
	tp->nhooks++;
	return GMTP_OK;
}

static void mock_hook_unregister(void *vtp, gmtp_hal_hook_fn fn, void *arg)
{
	struct gmtp_mock_tp *tp = vtp;

	if (M.in_hook)
		violation("H1: hook_unregister called from a hook");
	check_sleepable("hook_unregister");
	for (unsigned int i = 0; i < tp->nhooks; i++) {
		if (tp->hooks[i].fn == fn && tp->hooks[i].arg == arg) {
			tp->hooks[i] = tp->hooks[tp->nhooks - 1];
			tp->nhooks--;
			return;
		}
	}
}

static void check_rewrite(const struct gmtp_hal_hook_out *out,
			  const struct gmtp_hal_hook_meta *meta)
{
	const uint32_t known = GMTP_HAL_RW_DST_ADDR | GMTP_HAL_RW_TTL |
			       GMTP_HAL_RW_ENCAP_DPORT | GMTP_HAL_RW_L2 |
			       GMTP_HAL_RW_SRC_ADDR | GMTP_HAL_RW_OIF;

	if (out->rewrite & ~known)
		violation("H5: unknown rewrite flag");
	if ((out->rewrite & GMTP_HAL_RW_L2) &&
	    !(meta->valid & GMTP_HAL_HM_V_L2))
		violation("H5: L2 rewrite without a link-layer header");
	if ((out->rewrite & GMTP_HAL_RW_L2) &&
	    out->l2 > GMTP_HAL_L2_SET_DST)
		violation("H5: unknown L2 action");
	if ((out->rewrite & GMTP_HAL_RW_L2) &&
	    out->l2 == GMTP_HAL_L2_SET_DST &&
	    (out->l2_len == 0 || out->l2_len > GMTP_HAL_LLADDR_MAX))
		violation("H5: L2_SET_DST with a bad address length");
	if ((out->rewrite & GMTP_HAL_RW_L2) &&
	    out->l2 == GMTP_HAL_L2_SET_DST &&
	    (meta->valid & GMTP_HAL_HM_V_L2) &&
	    out->l2_len >= 1 && out->l2_len <= GMTP_HAL_LLADDR_MAX &&
	    out->l2_len != meta->l2_len)
		violation("H5: L2_SET_DST length does not match the link");
	if ((out->rewrite & GMTP_HAL_RW_SRC_ADDR) &&
	    out->src.family != meta->src.family)
		violation("H5: rewritten source of another family");
	if ((out->rewrite & GMTP_HAL_RW_OIF) && out->ifindex_out == 0)
		violation("H5: output interface rewrite to ifindex 0");
	if ((out->rewrite & GMTP_HAL_RW_ENCAP_DPORT) &&
	    !(meta->valid & GMTP_HAL_HM_V_ENCAP))
		violation("H5: encap port rewrite on a non-UDP packet");
	if ((out->rewrite & GMTP_HAL_RW_DST_ADDR) &&
	    out->dst.family != meta->dst.family)
		violation("H5: rewritten destination of another family");
}

enum gmtp_hal_verdict gmtp_mock_tp_run_hooks(struct gmtp_mock_tp *tp,
		enum gmtp_hal_hook_point point, gmtp_hal_pkt_t *pkt,
		const struct gmtp_hal_hook_meta *meta)
{
	/* Hooks registered while running are not called for this packet. */
	unsigned int n = tp->nhooks;

	for (unsigned int i = 0; i < n && i < tp->nhooks; i++) {
		unsigned int repeats = 0;

		if (!(tp->hooks[i].mask & GMTP_HAL_HOOK_MASK(point)))
			continue;
		for (;;) {
			struct gmtp_hal_hook_out out;
			enum gmtp_hal_verdict v;
			bool taken;

			memset(&out, 0, sizeof(out));
			M.in_hook = true;
			M.hook_pkt = pkt;
			M.hook_taken = false;
			M.atomic_depth++;      /* hooks are [atomic] */
			tp->hook_calls++;
			v = tp->hooks[i].fn(tp->hooks[i].arg, point, pkt,
					    meta, &out);
			M.atomic_depth--;
			taken = M.hook_taken;
			M.in_hook = false;
			M.hook_pkt = NULL;
			M.hook_taken = false;

			if (v == GMTP_HAL_CONSUMED) {
				if (!taken)
					violation("H3: CONSUMED without take()");
				return v;  /* pkt may be gone: do not touch */
			}
			if (taken) {
				violation("H3: take() but the verdict is not CONSUMED");
				return v;  /* ownership unclear: do not touch */
			}
			if (v != GMTP_HAL_PASS_REWRITTEN &&
			    v != GMTP_HAL_REPEAT && out.rewrite)
				violation("H5: rewrite requested without PASS_REWRITTEN");
			if (v == GMTP_HAL_DROP) {
				pkt_release(pkt); /* the adapter frees on DROP */
				return v;
			}
			if (v == GMTP_HAL_PASS_REWRITTEN ||
			    v == GMTP_HAL_REPEAT) {
				if (out.rewrite) {
					if (!(tp->caps & GMTP_HAL_TP_CAP_HOOK_REWRITE))
						violation("H5: rewrite without HOOK_REWRITE");
					check_rewrite(&out, meta);
					tp->rewrites++;
					tp->last_rewrite = out;
				}
				if (v == GMTP_HAL_PASS_REWRITTEN) {
					pkt->stack = true;
					return v;
				}
				tp->repeats++;
				if (++repeats > GMTP_HAL_REPEAT_MAX) {
					violation("H6: more than GMTP_HAL_REPEAT_MAX repetitions");
					pkt->stack = true;
					return GMTP_HAL_PASS;
				}
				continue;  /* same hook, same packet */
			}
			if (v != GMTP_HAL_PASS)
				violation("unknown hook verdict");
			break;             /* next hook */
		}
	}
	pkt->stack = true;              /* back to the stack (H3) */
	return GMTP_HAL_PASS;
}

const struct gmtp_hal_transport_ops gmtp_mock_tp_ops = {
	.version = GMTP_HAL_VERSION,
	.size = sizeof(struct gmtp_hal_transport_ops),
	.kind = GMTP_HAL_TP_UDP,
	.caps = GMTP_HAL_TP_CAP_MCAST | GMTP_HAL_TP_CAP_ONPATH_HOOKS |
		GMTP_HAL_TP_CAP_NONLOCAL_SRC | GMTP_HAL_TP_CAP_IPV6 |
		GMTP_HAL_TP_CAP_L2_REUSE | GMTP_HAL_TP_CAP_HOOK_REWRITE |
		GMTP_HAL_TP_CAP_ECN,
	.name = "mock",
	.tx_headroom = mock_tx_headroom,
	.tx = mock_tx,
	.route_lookup = mock_route_lookup,
	.iface_addr = mock_iface_addr,
	.mcast_join = mock_mcast_join,
	.mcast_leave = mock_mcast_leave,
	.hook_register = mock_hook_register,
	.hook_unregister = mock_hook_unregister,
};

/* ------------------------------------------------------------------ */
/* Mock socket upcalls                                                 */
/* ------------------------------------------------------------------ */
static void need_entered(struct gmtp_mock_sock *s, const char *op)
{
	char b[96];

	if (!s->entered) {
		snprintf(b, sizeof(b), "S3: %s outside enter()/exit()", op);
		violation(b);
	}
	if (M.locks_held) {
		snprintf(b, sizeof(b), "L2/S3: %s with a HAL lock held", op);
		violation(b);
	}
}

static int mock_enter(void *sk)
{
	struct gmtp_mock_sock *s = sk;

	if (M.locks_held)
		violation("L3: enter() with a core-global lock held");
	if (s->busy)
		return GMTP_EBUSY;
	if (s->entered)
		violation("S1: nested enter() on the same connection");
	s->entered = true;
	return GMTP_OK;
}

static void mock_exit(void *sk)
{
	struct gmtp_mock_sock *s = sk;

	if (!s->entered)
		violation("exit() without enter()");
	s->entered = false;
}

static int mock_deliver(void *sk, gmtp_hal_pkt_t *pkt)
{
	struct gmtp_mock_sock *s = sk;
	size_t len;

	if (borrowed(pkt)) {
		violation("H3: deliver of a borrowed packet without take()");
		return GMTP_EINVAL;
	}
	len = gmtp_hal_pkt_len(pkt);
	need_entered(s, "deliver");
	if (s->rcvbuf_limit && s->delivered_bytes + len > s->rcvbuf_limit) {
		gmtp_hal_pkt_free(pkt);
		return GMTP_ENOBUFS;
	}
	s->delivered++;
	s->delivered_bytes += len;
	gmtp_hal_pkt_free(pkt);
	return GMTP_OK;
}

static void mock_readable(void *sk)
{
	need_entered(sk, "readable");
	((struct gmtp_mock_sock *)sk)->readable++;
}

static void mock_writable(void *sk)
{
	need_entered(sk, "writable");
	((struct gmtp_mock_sock *)sk)->writable++;
}

static void mock_state_change(void *sk, enum gmtp_hal_sock_state new_state)
{
	struct gmtp_mock_sock *s = sk;

	need_entered(s, "state_change");
	if ((unsigned int)new_state > GMTP_HAL_SK_DELEGATED)
		violation("state_change: not an enum gmtp_hal_sock_state");
	s->state_changes++;
	s->last_state = new_state;
}

static void mock_error(void *sk, int err)
{
	struct gmtp_mock_sock *s = sk;

	need_entered(s, "error");
	if (err >= 0 || err < GMTP_EIO)
		violation("error: not a negative enum gmtp_err");
	s->errors++;
	s->last_error = err;
}

const struct gmtp_hal_sock_ops gmtp_mock_sock_ops = {
	.version = GMTP_HAL_VERSION,
	.size = sizeof(struct gmtp_hal_sock_ops),
	.enter = mock_enter,
	.exit = mock_exit,
	.deliver = mock_deliver,
	.readable = mock_readable,
	.writable = mock_writable,
	.state_change = mock_state_change,
	.error = mock_error,
};
