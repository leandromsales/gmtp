/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gmtp_hal_linux.c - HAL contract 0.2 for the Linux kernel and NUSE/DCE
 * (issue #71, ADR-0001 section 6). Compiles with -DGMTP_HAL_ENV_LINUX_KERNEL.
 *
 * Native objects are embedded in the 128-byte opaque HAL storage. The
 * PREEMPT_RT + lockdep probe in os/linux/rt/hal-size-probe/ confirmed
 * that timer_list, spinlock_t and work_struct fit (section 15.2(a)).
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/timer.h>
#include <linux/workqueue.h>
#include <linux/random.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/jiffies.h>
#include <linux/version.h>
#include <linux/netdevice.h>
#include <linux/inetdevice.h>
#include <linux/bug.h>
#include <linux/etherdevice.h>
#include <linux/atomic.h>
#include <linux/stdarg.h>

#include "gmtp_hal.h"

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 15, 0)
#define gmtp_timer_del(t)		timer_delete(t)
#define gmtp_timer_del_sync(t)		timer_delete_sync(t)
#else
#define gmtp_timer_del(t)		del_timer(t)
#define gmtp_timer_del_sync(t)		del_timer_sync(t)
#endif

/* ------------------------------------------------------------------ */
/* Opaque-storage layouts                                              */
/* ------------------------------------------------------------------ */

struct gmtp_linux_timer {
	struct timer_list timer;
	gmtp_hal_timer_fn fn;
	void *arg;
	u8 inited;
};

struct gmtp_linux_lock {
	spinlock_t lock;
	u8 inited;
};

struct gmtp_linux_work {
	struct work_struct work;
	gmtp_hal_work_fn fn;
	void *arg;
	u8 inited;
};

GMTP_HAL_STATIC_ASSERT(sizeof(struct gmtp_linux_timer) <= sizeof(gmtp_hal_timer_t),
		       "timer_list does not fit GMTP_HAL_TIMER_STORAGE");
/* On K1 (PREEMPT_RT + lockdep + DEBUG_SPINLOCK) this exceeds 128 bytes;
 * the in-tree Makefile sets GMTP_HAL_LOCK_STORAGE_WORDS=32 (256 bytes).
 */
GMTP_HAL_STATIC_ASSERT(sizeof(struct gmtp_linux_lock) <= sizeof(gmtp_hal_lock_t),
		       "spinlock_t does not fit GMTP_HAL_LOCK_STORAGE");
GMTP_HAL_STATIC_ASSERT(sizeof(struct gmtp_linux_work) <= sizeof(gmtp_hal_work_t),
		       "work_struct does not fit GMTP_HAL_WORK_STORAGE");
GMTP_HAL_STATIC_ASSERT(__alignof__(struct gmtp_linux_timer) <= __alignof__(gmtp_hal_timer_t),
		       "timer alignment exceeds opaque storage");
GMTP_HAL_STATIC_ASSERT(__alignof__(struct gmtp_linux_lock) <= __alignof__(gmtp_hal_lock_t),
		       "lock alignment exceeds opaque storage");
GMTP_HAL_STATIC_ASSERT(__alignof__(struct gmtp_linux_work) <= __alignof__(gmtp_hal_work_t),
		       "work alignment exceeds opaque storage");

static struct gmtp_linux_timer *as_timer(gmtp_hal_timer_t *t)
{
	return (struct gmtp_linux_timer *)t;
}

static const struct gmtp_linux_timer *as_timer_c(const gmtp_hal_timer_t *t)
{
	return (const struct gmtp_linux_timer *)t;
}

static struct gmtp_linux_lock *as_lock(gmtp_hal_lock_t *l)
{
	return (struct gmtp_linux_lock *)l;
}

static struct gmtp_linux_work *as_work(gmtp_hal_work_t *w)
{
	return (struct gmtp_linux_work *)w;
}

/* ------------------------------------------------------------------ */
/* Version, caps, clock, division                                      */
/* ------------------------------------------------------------------ */

uint32_t gmtp_hal_version(void)
{
	return GMTP_HAL_VERSION;
}
EXPORT_SYMBOL_GPL(gmtp_hal_version);

uint32_t gmtp_hal_caps(void)
{
	return GMTP_HAL_CAP_THREADS | GMTP_HAL_CAP_SLEEPABLE |
	       GMTP_HAL_CAP_OBJ_CACHE | GMTP_HAL_CAP_HW_RNG_SEED;
}
EXPORT_SYMBOL_GPL(gmtp_hal_caps);

uint64_t gmtp_hal_now_ns(void)
{
	return (uint64_t)ktime_get_ns();
}
EXPORT_SYMBOL_GPL(gmtp_hal_now_ns);

uint32_t gmtp_hal_now_ms32(void)
{
	return (uint32_t)div_u64(ktime_get_ns(), 1000000ull);
}
EXPORT_SYMBOL_GPL(gmtp_hal_now_ms32);

uint64_t gmtp_hal_div64_u64(uint64_t a, uint64_t b)
{
	if (b == 0)
		return 0;
	return div64_u64(a, b);
}
EXPORT_SYMBOL_GPL(gmtp_hal_div64_u64);

/* ------------------------------------------------------------------ */
/* Timers                                                              */
/* ------------------------------------------------------------------ */

static void gmtp_linux_timer_cb(struct timer_list *t)
{
	struct gmtp_linux_timer *lt = timer_container_of(lt, t, timer);

	if (lt->fn)
		lt->fn((gmtp_hal_timer_t *)lt, lt->arg);
}

int gmtp_hal_timer_init(gmtp_hal_timer_t *timer, gmtp_hal_timer_fn fn, void *arg)
{
	struct gmtp_linux_timer *lt;

	if (!timer || !fn)
		return GMTP_EINVAL;
	lt = as_timer(timer);
	if (lt->inited)
		return GMTP_EINVAL; /* T6 */
	memset(lt, 0, sizeof(*lt));
	lt->fn = fn;
	lt->arg = arg;
	timer_setup(&lt->timer, gmtp_linux_timer_cb, 0);
	lt->inited = 1;
	return GMTP_OK;
}
EXPORT_SYMBOL_GPL(gmtp_hal_timer_init);

void gmtp_hal_timer_arm(gmtp_hal_timer_t *timer, uint64_t delay_ns)
{
	struct gmtp_linux_timer *lt = as_timer(timer);
	unsigned long delay;

	if (!lt || !lt->inited)
		return;
	/* T5: never early. Saturate an overflow to a far-future expiry. */
	if (delay_ns > (uint64_t)MAX_JIFFY_OFFSET * (NSEC_PER_SEC / HZ))
		delay = MAX_JIFFY_OFFSET;
	else
		delay = nsecs_to_jiffies(delay_ns);
	mod_timer(&lt->timer, jiffies + delay);
}
EXPORT_SYMBOL_GPL(gmtp_hal_timer_arm);

bool gmtp_hal_timer_cancel(gmtp_hal_timer_t *timer)
{
	struct gmtp_linux_timer *lt = as_timer(timer);

	if (!lt || !lt->inited)
		return false;
	return gmtp_timer_del(&lt->timer) != 0;
}
EXPORT_SYMBOL_GPL(gmtp_hal_timer_cancel);

void gmtp_hal_timer_cancel_sync(gmtp_hal_timer_t *timer)
{
	struct gmtp_linux_timer *lt = as_timer(timer);

	if (!lt || !lt->inited)
		return;
	gmtp_timer_del_sync(&lt->timer);
}
EXPORT_SYMBOL_GPL(gmtp_hal_timer_cancel_sync);

bool gmtp_hal_timer_pending(const gmtp_hal_timer_t *timer)
{
	const struct gmtp_linux_timer *lt = as_timer_c(timer);

	if (!lt || !lt->inited)
		return false;
	return timer_pending(&lt->timer);
}
EXPORT_SYMBOL_GPL(gmtp_hal_timer_pending);

void gmtp_hal_timer_destroy(gmtp_hal_timer_t *timer)
{
	struct gmtp_linux_timer *lt = as_timer(timer);

	if (!lt || !lt->inited)
		return;
	gmtp_timer_del(&lt->timer);
	lt->fn = NULL;
	lt->inited = 0;
}
EXPORT_SYMBOL_GPL(gmtp_hal_timer_destroy);

/* ------------------------------------------------------------------ */
/* Memory                                                              */
/* ------------------------------------------------------------------ */

static gfp_t gmtp_linux_gfp(unsigned int flags)
{
	gfp_t gfp = (flags & GMTP_HAL_ALLOC_MAY_SLEEP) ? GFP_KERNEL : GFP_ATOMIC;

	if (flags & GMTP_HAL_ALLOC_ZERO)
		gfp |= __GFP_ZERO;
	return gfp;
}

void *gmtp_hal_alloc(size_t size, unsigned int flags)
{
	if (size == 0)
		return NULL;
	return kmalloc(size, gmtp_linux_gfp(flags));
}
EXPORT_SYMBOL_GPL(gmtp_hal_alloc);

void gmtp_hal_free(void *ptr)
{
	kfree(ptr);
}
EXPORT_SYMBOL_GPL(gmtp_hal_free);

struct gmtp_hal_cache {
	struct kmem_cache *cache;
};

gmtp_hal_cache_t *gmtp_hal_cache_create(const char *name, size_t obj_size)
{
	struct gmtp_hal_cache *c;

	if (!name || obj_size == 0)
		return NULL;
	c = kmalloc(sizeof(*c), GFP_KERNEL);
	if (!c)
		return NULL;
	c->cache = kmem_cache_create(name, obj_size, 0, SLAB_HWCACHE_ALIGN, NULL);
	if (!c->cache) {
		kfree(c);
		return NULL;
	}
	return c;
}
EXPORT_SYMBOL_GPL(gmtp_hal_cache_create);

void gmtp_hal_cache_destroy(gmtp_hal_cache_t *cache)
{
	if (!cache)
		return;
	kmem_cache_destroy(cache->cache);
	kfree(cache);
}
EXPORT_SYMBOL_GPL(gmtp_hal_cache_destroy);

void *gmtp_hal_cache_alloc(gmtp_hal_cache_t *cache, unsigned int flags)
{
	if (!cache || !cache->cache)
		return NULL;
	return kmem_cache_alloc(cache->cache, gmtp_linux_gfp(flags));
}
EXPORT_SYMBOL_GPL(gmtp_hal_cache_alloc);

void gmtp_hal_cache_free(gmtp_hal_cache_t *cache, void *obj)
{
	if (!cache || !obj)
		return;
	kmem_cache_free(cache->cache, obj);
}
EXPORT_SYMBOL_GPL(gmtp_hal_cache_free);

/* ------------------------------------------------------------------ */
/* Locks and atomics                                                   */
/* ------------------------------------------------------------------ */

int gmtp_hal_lock_init(gmtp_hal_lock_t *lock)
{
	struct gmtp_linux_lock *ll;

	if (!lock)
		return GMTP_EINVAL;
	ll = as_lock(lock);
	memset(ll, 0, sizeof(*ll));
	spin_lock_init(&ll->lock);
	ll->inited = 1;
	return GMTP_OK;
}
EXPORT_SYMBOL_GPL(gmtp_hal_lock_init);

void gmtp_hal_lock_destroy(gmtp_hal_lock_t *lock)
{
	struct gmtp_linux_lock *ll = as_lock(lock);

	if (!ll)
		return;
	ll->inited = 0;
}
EXPORT_SYMBOL_GPL(gmtp_hal_lock_destroy);

void gmtp_hal_lock(gmtp_hal_lock_t *lock)
{
	/* L1: also exclude [atomic] contexts (becomes a sleeping lock on RT). */
	spin_lock_bh(&as_lock(lock)->lock);
}
EXPORT_SYMBOL_GPL(gmtp_hal_lock);

void gmtp_hal_unlock(gmtp_hal_lock_t *lock)
{
	spin_unlock_bh(&as_lock(lock)->lock);
}
EXPORT_SYMBOL_GPL(gmtp_hal_unlock);

uint32_t gmtp_hal_atomic32_load(const gmtp_hal_atomic32_t *a)
{
	return READ_ONCE(a->value);
}
EXPORT_SYMBOL_GPL(gmtp_hal_atomic32_load);

void gmtp_hal_atomic32_store(gmtp_hal_atomic32_t *a, uint32_t v)
{
	WRITE_ONCE(a->value, v);
}
EXPORT_SYMBOL_GPL(gmtp_hal_atomic32_store);

uint32_t gmtp_hal_atomic32_add(gmtp_hal_atomic32_t *a, uint32_t delta)
{
	uint32_t old, newv;

	do {
		old = READ_ONCE(a->value);
		newv = old + delta;
	} while (cmpxchg(&a->value, old, newv) != old);
	return newv;
}
EXPORT_SYMBOL_GPL(gmtp_hal_atomic32_add);

bool gmtp_hal_atomic32_cas(gmtp_hal_atomic32_t *a, uint32_t expected,
			   uint32_t desired)
{
	return cmpxchg(&a->value, expected, desired) == expected;
}
EXPORT_SYMBOL_GPL(gmtp_hal_atomic32_cas);

/* ------------------------------------------------------------------ */
/* Deferred work                                                       */
/* ------------------------------------------------------------------ */

static void gmtp_linux_work_cb(struct work_struct *w)
{
	struct gmtp_linux_work *lw = container_of(w, struct gmtp_linux_work, work);

	if (lw->fn)
		lw->fn((gmtp_hal_work_t *)lw, lw->arg);
}

int gmtp_hal_work_init(gmtp_hal_work_t *work, gmtp_hal_work_fn fn, void *arg)
{
	struct gmtp_linux_work *lw;

	if (!work || !fn)
		return GMTP_EINVAL;
	lw = as_work(work);
	if (lw->inited)
		return GMTP_EINVAL; /* T6 / W2 */
	memset(lw, 0, sizeof(*lw));
	lw->fn = fn;
	lw->arg = arg;
	INIT_WORK(&lw->work, gmtp_linux_work_cb);
	lw->inited = 1;
	return GMTP_OK;
}
EXPORT_SYMBOL_GPL(gmtp_hal_work_init);

bool gmtp_hal_work_queue(gmtp_hal_work_t *work)
{
	struct gmtp_linux_work *lw = as_work(work);

	if (!lw || !lw->inited)
		return false;
	return queue_work(system_wq, &lw->work);
}
EXPORT_SYMBOL_GPL(gmtp_hal_work_queue);

void gmtp_hal_work_cancel_sync(gmtp_hal_work_t *work)
{
	struct gmtp_linux_work *lw = as_work(work);

	if (!lw || !lw->inited)
		return;
	cancel_work_sync(&lw->work);
}
EXPORT_SYMBOL_GPL(gmtp_hal_work_cancel_sync);

void gmtp_hal_work_destroy(gmtp_hal_work_t *work)
{
	struct gmtp_linux_work *lw = as_work(work);

	if (!lw || !lw->inited)
		return;
	cancel_work_sync(&lw->work);
	lw->fn = NULL;
	lw->inited = 0;
}
EXPORT_SYMBOL_GPL(gmtp_hal_work_destroy);

/* ------------------------------------------------------------------ */
/* Randomness, identity, logging                                       */
/* ------------------------------------------------------------------ */

void gmtp_hal_random_bytes(void *buf, size_t len)
{
	if (buf && len)
		get_random_bytes(buf, len);
}
EXPORT_SYMBOL_GPL(gmtp_hal_random_bytes);

uint32_t gmtp_hal_initial_seq(const struct gmtp_hal_addr *local,
			      uint16_t local_port,
			      const struct gmtp_hal_addr *remote,
			      uint16_t remote_port)
{
	uint32_t seq;

	/* secure_gmtp_sequence_number() is registered by the host patch;
	 * a hashed random is a safe fallback that stays unpredictable. */
	get_random_bytes(&seq, sizeof(seq));
	if (local)
		seq ^= (uint32_t)local->bytes[0] << 24 |
		       (uint32_t)local->bytes[1] << 16 |
		       (uint32_t)local->bytes[2] << 8 |
		       (uint32_t)local->bytes[3];
	seq ^= ((uint32_t)local_port << 16) | remote_port;
	if (remote)
		seq ^= (uint32_t)remote->bytes[0] << 16 |
		       (uint32_t)remote->bytes[3];
	return seq;
}
EXPORT_SYMBOL_GPL(gmtp_hal_initial_seq);

int gmtp_hal_node_id(uint8_t out[GMTP_HAL_NODE_ID_LEN])
{
	static u8 cached[GMTP_HAL_NODE_ID_LEN];
	static DEFINE_SPINLOCK(id_lock);
	static bool have_id;
	unsigned long flags;

	if (!out)
		return GMTP_EINVAL;

	spin_lock_irqsave(&id_lock, flags);
	if (!have_id) {
		struct net_device *dev;
		u8 acc[GMTP_HAL_NODE_ID_LEN];
		int n = 0;

		memset(acc, 0, sizeof(acc));
		rcu_read_lock();
		for_each_netdev_rcu(&init_net, dev) {
			if (dev->addr_len >= 6 && !is_zero_ether_addr(dev->dev_addr)) {
				int i;

				for (i = 0; i < 6; i++)
					acc[(n * 6 + i) % GMTP_HAL_NODE_ID_LEN] ^=
						dev->dev_addr[i];
				if (++n >= 10)
					break;
			}
		}
		rcu_read_unlock();
		if (n == 0)
			get_random_bytes(acc, sizeof(acc));
		memcpy(cached, acc, sizeof(cached));
		have_id = true;
	}
	memcpy(out, cached, GMTP_HAL_NODE_ID_LEN);
	spin_unlock_irqrestore(&id_lock, flags);
	return GMTP_OK;
}
EXPORT_SYMBOL_GPL(gmtp_hal_node_id);

void gmtp_hal_log(enum gmtp_hal_log_level level, const char *fmt, ...)
{
	struct va_format vaf;
	va_list ap;
	int kern;

	switch (level) {
	case GMTP_HAL_LOG_ERR:
		kern = LOGLEVEL_ERR;
		break;
	case GMTP_HAL_LOG_WARN:
		kern = LOGLEVEL_WARNING;
		break;
	case GMTP_HAL_LOG_INFO:
		kern = LOGLEVEL_INFO;
		break;
	default:
		kern = LOGLEVEL_DEBUG;
		break;
	}
	va_start(ap, fmt);
	vaf.fmt = fmt;
	vaf.va = &ap;
	printk("<%d>gmtp: %pV\n", kern, &vaf);
	va_end(ap);
}
EXPORT_SYMBOL_GPL(gmtp_hal_log);

void gmtp_hal_assert_fail(const char *expr, const char *file, int line)
{
	/* WARN-like, not BUG-like: the core then fails the current operation. */
	WARN(1, "gmtp HAL assert failed: %s at %s:%d\n", expr, file, line);
}
EXPORT_SYMBOL_GPL(gmtp_hal_assert_fail);
