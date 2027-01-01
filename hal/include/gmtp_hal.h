/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * gmtp_hal.h - Hardware/OS Abstraction Layer (HAL) contract of the
 * portable GMTP core.
 *
 * Normative text: docs/architecture/multi-os.md (ADR-0001), section 6.
 * This header is the only interface through which code under core/ may
 * reach the operating system. Every port (Linux kernel, PREEMPT_RT,
 * Windows user mode/raw IP/WSK, Android, Apple, FreeBSD, Zephyr and the
 * embedded stacks) implements it once, under os/<os>/ (or, for the shared
 * user-space backends, under lib/libgmtp/backends/).
 *
 * Status: HAL contract 0.3 (draft until the ADR is merged). See section 2
 * for the compatibility rule while the major version is 0.
 *
 * Rules that apply to every declaration below:
 *   - C11 (ISO/IEC 9899:2011). The header must compile on its own with
 *     -std=c11 -ffreestanding -Wall -Wextra -Werror -pedantic (GCC and
 *     Clang), with MSVC /std:c11, and as C++11 or later (-pedantic) for
 *     ports written in C++. No VLAs, no bitfields, no floating point.
 *   - Context tags. Every function and every ops-table member carries one.
 *     [any]: callable from any context, never sleeps.
 *     [atomic]: callable from atomic context (Linux softirq/BH, Windows
 *     DISPATCH_LEVEL, FreeBSD callout/netisr, RTOS ISR-deferred thread)
 *     and from sleepable context; never sleeps.
 *     [sleepable]: only from a context that may block (Linux process
 *     context, Windows PASSIVE_LEVEL, user-space thread), never with a
 *     HAL lock held (L2), never from a timer callback or a hook.
 *     Allocating functions are [sleepable] when called with
 *     GMTP_HAL_ALLOC_MAY_SLEEP and [atomic] otherwise.
 *   - Errors are 0 or a negative enum gmtp_err value; adapters translate
 *     errno/NTSTATUS/etc. to these codes. Allocation failure is always
 *     GMTP_ENOMEM. Functions returning pointers return NULL on failure.
 *   - Ownership: a function that "consumes" a packet owns it after the
 *     call, on success and on error alike.
 */
#ifndef GMTP_HAL_H
#define GMTP_HAL_H

/* ------------------------------------------------------------------ */
/* 1. Environment: fixed-width types and memory primitives             */
/* ------------------------------------------------------------------ */
/*
 * Exactly one environment applies:
 *   GMTP_HAL_ENV_HEADER        a port-provided header (quoted path) that
 *                              defines uint8_t..uint64_t, int32_t,
 *                              int64_t, size_t, bool, true, false, NULL
 *                              and gmtp_hal_memcpy/memmove/memset/memcmp.
 *                              Used by kernels that are neither Linux
 *                              nor hosted C (FreeBSD KLD, Windows WSK),
 *                              and by the CI freestanding check
 *                              (tests/ci/env_stub.h).
 *   GMTP_HAL_ENV_LINUX_KERNEL  Linux kernel and the DCE/NUSE library
 *                              (kernel builds use -nostdinc, so the C
 *                              library headers are not available).
 *   (default)                  C11 hosted or freestanding: only the
 *                              freestanding headers of C11 4p6.
 */
#if defined(GMTP_HAL_ENV_HEADER)
#include GMTP_HAL_ENV_HEADER
#elif defined(GMTP_HAL_ENV_LINUX_KERNEL)
#include <linux/types.h>
#include <linux/stddef.h>
#include <linux/string.h>
#define gmtp_hal_memcpy(d, s, n)  memcpy((d), (s), (n))
#define gmtp_hal_memmove(d, s, n) memmove((d), (s), (n))
#define gmtp_hal_memset(d, c, n)  memset((d), (c), (n))
#define gmtp_hal_memcmp(a, b, n)  memcmp((a), (b), (n))
/*
 * linux/types.h does not provide the C11 stdint limit macros (and
 * i386 kernel builds in particular do not pull them in from elsewhere).
 * Mirror tests/ci/env_stub.h so core/ can use UINT64_MAX / INT64_* portably.
 */
#ifndef UINT32_MAX
#define UINT32_MAX (~(uint32_t)0)
#endif
#ifndef UINT64_MAX
#define UINT64_MAX (~(uint64_t)0)
#endif
#ifndef INT64_MAX
#define INT64_MAX  ((int64_t)(UINT64_MAX >> 1))
#endif
#ifndef INT64_MIN
#define INT64_MIN  (-INT64_MAX - 1)
#endif
#else
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#if defined(__GNUC__) || defined(__clang__)
/* GCC requires a freestanding environment to provide these four symbols. */
#define gmtp_hal_memcpy(d, s, n)  __builtin_memcpy((d), (s), (n))
#define gmtp_hal_memmove(d, s, n) __builtin_memmove((d), (s), (n))
#define gmtp_hal_memset(d, c, n)  __builtin_memset((d), (c), (n))
#define gmtp_hal_memcmp(a, b, n)  __builtin_memcmp((a), (b), (n))
#else
#include <string.h>
#define gmtp_hal_memcpy(d, s, n)  memcpy((d), (s), (n))
#define gmtp_hal_memmove(d, s, n) memmove((d), (s), (n))
#define gmtp_hal_memset(d, c, n)  memset((d), (c), (n))
#define gmtp_hal_memcmp(a, b, n)  memcmp((a), (b), (n))
#endif
#endif

#if defined(__GNUC__) || defined(__clang__)
#define GMTP_HAL_PRINTF(fmt_idx, arg_idx) \
	__attribute__((format(printf, fmt_idx, arg_idx)))
#else
#define GMTP_HAL_PRINTF(fmt_idx, arg_idx)
#endif

/* C11 _Static_assert; C++11 static_assert (a keyword there). */
#if defined(__cplusplus)
#define GMTP_HAL_STATIC_ASSERT(expr, msg) static_assert(expr, msg)
#else
#define GMTP_HAL_STATIC_ASSERT(expr, msg) _Static_assert(expr, msg)
#endif

/* Freestanding offsetof (no <stddef.h>). */
#ifndef GMTP_HAL_OFFSETOF
# if defined(_MSC_VER) && !defined(__clang__)
#  define GMTP_HAL_OFFSETOF(type, member) ((size_t)&(((type *)0)->member))
# else
#  define GMTP_HAL_OFFSETOF(type, member) __builtin_offsetof(type, member)
# endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* 2. Versioning                                                       */
/* ------------------------------------------------------------------ */
#define GMTP_HAL_VERSION_MAJOR 0
#define GMTP_HAL_VERSION_MINOR 3
#define GMTP_HAL_VERSION \
	((uint32_t)((GMTP_HAL_VERSION_MAJOR << 16) | GMTP_HAL_VERSION_MINOR))

/*
 * [any] Version of the contract the adapter implements.
 * While the major number is 0, any minor bump may change the contract
 * incompatibly: the core refuses to start (GMTP_ENOTSUP) unless major
 * AND minor are equal to the ones it was compiled against. From 1.0 on,
 * minor bumps are additive only (new functions, new members appended to
 * ops tables, whose size field tells which members exist); the core then
 * refuses a different major number or an adapter minor number lower than
 * its own.
 */
uint32_t gmtp_hal_version(void);

/* ------------------------------------------------------------------ */
/* 3. Error model                                                      */
/* ------------------------------------------------------------------ */
#ifndef GMTP_ERR_DEFINED
#define GMTP_ERR_DEFINED
enum gmtp_err {
	GMTP_OK = 0,
	GMTP_ENOMEM = -1,        /* allocation failed */
	GMTP_EINVAL = -2,        /* bad argument or malformed packet */
	GMTP_EAGAIN = -3,        /* try again later (queue full, busy) */
	GMTP_ENOBUFS = -4,       /* no packet buffer / receive buffer full */
	GMTP_EMSGSIZE = -5,      /* larger than MTU or headroom/tailroom */
	GMTP_ENOTCONN = -6,
	GMTP_ECONNREFUSED = -7,
	GMTP_ECONNRESET = -8,
	GMTP_ETIMEDOUT = -9,
	GMTP_EPROTO = -10,       /* protocol violation */
	GMTP_ENOTSUP = -11,      /* capability absent on this port */
	GMTP_EADDRNOTAVAIL = -12,
	GMTP_EHOSTUNREACH = -13, /* no route */
	GMTP_EBUSY = -14,        /* connection owned by another context */
	GMTP_ENOENT = -15,
	GMTP_EEXIST = -16,
	GMTP_EIO = -17           /* lower-layer failure not listed above */
};
#endif /* GMTP_ERR_DEFINED */

/* ------------------------------------------------------------------ */
/* 4. Capabilities of the platform                                     */
/* ------------------------------------------------------------------ */
#define GMTP_HAL_CAP_THREADS     (1u << 0) /* concurrent contexts exist */
#define GMTP_HAL_CAP_SLEEPABLE   (1u << 1) /* deferred work can sleep */
#define GMTP_HAL_CAP_OBJ_CACHE   (1u << 2) /* native object caches */
#define GMTP_HAL_CAP_HW_RNG_SEED (1u << 3) /* RNG seeded from OS entropy */

/* [any] Bit set of GMTP_HAL_CAP_* flags. Constant after start-up. */
uint32_t gmtp_hal_caps(void);

/* ------------------------------------------------------------------ */
/* 5. Opaque storage for OS objects embedded in core structures        */
/* ------------------------------------------------------------------ */
/*
 * The core embeds timers, locks and work items in its own structures
 * (as the Linux code embeds struct timer_list today) so that creating
 * them cannot fail for lack of memory. Each adapter checks with
 * GMTP_HAL_STATIC_ASSERT that its native object fits; a port whose
 * native object is larger overrides the size with -D at build time.
 */
#ifndef GMTP_HAL_TIMER_STORAGE_WORDS
#define GMTP_HAL_TIMER_STORAGE_WORDS 16 /* 128 bytes */
#endif
#ifndef GMTP_HAL_LOCK_STORAGE_WORDS
#define GMTP_HAL_LOCK_STORAGE_WORDS 16  /* 128 bytes (lockdep, RT) */
#endif
#ifndef GMTP_HAL_WORK_STORAGE_WORDS
#define GMTP_HAL_WORK_STORAGE_WORDS 16  /* 128 bytes */
#endif

typedef struct gmtp_hal_timer {
	uint64_t opaque[GMTP_HAL_TIMER_STORAGE_WORDS];
} gmtp_hal_timer_t;

typedef struct gmtp_hal_lock {
	uint64_t opaque[GMTP_HAL_LOCK_STORAGE_WORDS];
} gmtp_hal_lock_t;

typedef struct gmtp_hal_work {
	uint64_t opaque[GMTP_HAL_WORK_STORAGE_WORDS];
} gmtp_hal_work_t;

/* ------------------------------------------------------------------ */
/* 6. Monotonic clock                                                  */
/* ------------------------------------------------------------------ */
/*
 * [any] Nanoseconds on a monotonic clock: never goes backwards, not
 * affected by wall-clock changes, resolution 1 ms or better. The origin
 * is arbitrary and differs between ports and between boots.
 */
uint64_t gmtp_hal_now_ns(void);

/*
 * [any] A 32-bit millisecond counter for on-wire timestamps (today
 * jiffies_to_msecs(jiffies) in output.c). Only differences computed
 * modulo 2^32 between two values of the same node are meaningful: the
 * origin is arbitrary (Linux starts jiffies at INITIAL_JIFFIES, shortly
 * before the 32-bit wrap, include/linux/jiffies.h), so the value is not
 * "time since boot" and wraps. Golden vectors (#67) therefore mask
 * timestamp fields or inject them through the mock clock.
 */
uint32_t gmtp_hal_now_ms32(void);

/*
 * [any] a / b for 64-bit operands, b != 0. The core never writes a 64-bit
 * '/' or '%' itself: 32-bit Linux kernels have no libgcc helper for it,
 * which is why mcc/mcc_proto.h uses div64_u64() today.
 */
uint64_t gmtp_hal_div64_u64(uint64_t a, uint64_t b);

/* ------------------------------------------------------------------ */
/* 7. Timers                                                           */
/* ------------------------------------------------------------------ */
/*
 * One-shot timers. Periodic behaviour is obtained by re-arming from the
 * callback, which is what every GMTP timer does today (ucc.c,
 * mcc-inter.c, timer.c). Invariants:
 *   T1  A callback of a given timer never runs concurrently with itself.
 *   T2  Callbacks run in [atomic] context. They are NOT serialized with
 *       packet input of the same connection by the HAL; the core enters
 *       the connection with gmtp_hal_sock_ops.enter() (section 15).
 *   T3  arm() on a pending timer moves its expiry (mod_timer semantics).
 *   T4  cancel_sync() is [sleepable]; it must not be called from the
 *       timer's own callback nor while holding any lock the callback
 *       takes (waiting for a running callback is not possible at Windows
 *       DISPATCH_LEVEL or in an RTOS ISR-deferred context).
 *   T5  Expiry is never early; it may be late by the port's timer
 *       granularity (one jiffy on Linux, one tick on RTOS). An expiry
 *       that would overflow the clock saturates ("never" in practice).
 *   T6  init() requires storage that is not an initialised timer: a
 *       timer is initialised once and destroyed once (Linux timer_setup()
 *       on a pending timer corrupts the timer wheel). Re-initialising
 *       without destroy() is a contract violation.
 */
typedef void (*gmtp_hal_timer_fn)(gmtp_hal_timer_t *timer, void *arg);

/* [any] Prepare an embedded timer. Returns GMTP_OK or GMTP_ENOMEM; an adapter
 * that detects a T6 violation returns GMTP_EINVAL (the mock does). */
int gmtp_hal_timer_init(gmtp_hal_timer_t *timer, gmtp_hal_timer_fn fn,
			void *arg);
/* [any] (Re-)arm to fire delay_ns from now (T3, T5). */
void gmtp_hal_timer_arm(gmtp_hal_timer_t *timer, uint64_t delay_ns);
/* [any] Deactivate; true if it was pending. Does not wait (timer_delete). */
bool gmtp_hal_timer_cancel(gmtp_hal_timer_t *timer);
/* [sleepable] Deactivate and wait for a running callback to finish
 * (timer_delete_sync); see T4. */
void gmtp_hal_timer_cancel_sync(gmtp_hal_timer_t *timer);
/* [any] true if armed and not yet fired. */
bool gmtp_hal_timer_pending(const gmtp_hal_timer_t *timer);
/* [any] Release native resources; the timer must not be pending nor
 * running (call cancel_sync() first). */
void gmtp_hal_timer_destroy(gmtp_hal_timer_t *timer);

/* ------------------------------------------------------------------ */
/* 8. Memory                                                           */
/* ------------------------------------------------------------------ */
#define GMTP_HAL_ALLOC_MAY_SLEEP (1u << 0) /* GFP_KERNEL-like; [sleepable] */
#define GMTP_HAL_ALLOC_ZERO      (1u << 1) /* zero-fill */
/* flags without MAY_SLEEP mean "must not sleep" (GFP_ATOMIC-like). */

/*
 * [atomic], or [sleepable] with GMTP_HAL_ALLOC_MAY_SLEEP. Memory returned
 * is aligned for any of the C types used by the core (at least
 * alignof(uint64_t) and alignof(void *)). Allocation may fail (NULL); the
 * core handles NULL on every call. There is no realloc.
 */
void *gmtp_hal_alloc(size_t size, unsigned int flags);
void gmtp_hal_free(void *ptr); /* [any] NULL is a no-op */

/*
 * Fixed-size object caches (Linux kmem_cache, used today by
 * mcc/packet_history.c and mcc/loss_interval.c; Windows lookaside lists;
 * FreeBSD uma(9); Zephyr k_mem_slab). A port without native caches may
 * implement them on top of gmtp_hal_alloc().
 */
typedef struct gmtp_hal_cache gmtp_hal_cache_t;
/* [sleepable] NULL on failure. */
gmtp_hal_cache_t *gmtp_hal_cache_create(const char *name, size_t obj_size);
/* [sleepable] Every object must have been freed. NULL is a no-op. */
void gmtp_hal_cache_destroy(gmtp_hal_cache_t *cache);
/* [atomic], or [sleepable] with GMTP_HAL_ALLOC_MAY_SLEEP. */
void *gmtp_hal_cache_alloc(gmtp_hal_cache_t *cache, unsigned int flags);
void gmtp_hal_cache_free(gmtp_hal_cache_t *cache, void *obj); /* [any] */

/* ------------------------------------------------------------------ */
/* 9. Locks and atomics                                                */
/* ------------------------------------------------------------------ */
/*
 * Short, non-recursive mutual exclusion for core-global tables (relay
 * table, client/reporter tables, multicast address allocator: today
 * gmtp_client_table_lock and gmtp_mcst_lock with spin_lock_bh).
 * Invariants:
 *   L1  Excludes every context that takes the same lock, including
 *       [atomic] contexts (Linux: spin_lock_bh; it becomes a sleeping
 *       rt_mutex-based lock on PREEMPT_RT, which is allowed).
 *   L2  While a HAL lock is held the core never calls a [sleepable]
 *       function, never calls timer_cancel_sync(), never calls a
 *       gmtp_hal_sock_ops upcall and never takes a connection
 *       (sock_ops.enter). Transmission (transport tx) is allowed.
 *   L3  Lock order: connection (enter) -> core-global locks in rank
 *       order (documented in the ADR) -> adapter-internal locks.
 *   L4  On a port without GMTP_HAL_CAP_THREADS the functions may be
 *       no-ops.
 */
int gmtp_hal_lock_init(gmtp_hal_lock_t *lock);   /* [any] GMTP_OK or GMTP_ENOMEM */
void gmtp_hal_lock_destroy(gmtp_hal_lock_t *lock); /* [any] not held */
void gmtp_hal_lock(gmtp_hal_lock_t *lock);       /* [atomic] */
void gmtp_hal_unlock(gmtp_hal_lock_t *lock);     /* [atomic] */

/*
 * 32-bit atomic counters for statistics and reference counts. Sequentially
 * consistent. Kept as functions because MSVC's C11 mode has no conforming
 * <stdatomic.h> and the Linux kernel has its own atomic_t. All [any].
 */
typedef struct gmtp_hal_atomic32 {
	volatile uint32_t value; /* accessed only through the functions */
} gmtp_hal_atomic32_t;

uint32_t gmtp_hal_atomic32_load(const gmtp_hal_atomic32_t *a);   /* [any] */
void gmtp_hal_atomic32_store(gmtp_hal_atomic32_t *a, uint32_t v); /* [any] */
/* [any] Adds delta (two's complement) and returns the new value. */
uint32_t gmtp_hal_atomic32_add(gmtp_hal_atomic32_t *a, uint32_t delta);
/* [any] Returns true and stores desired if *a == expected. */
bool gmtp_hal_atomic32_cas(gmtp_hal_atomic32_t *a, uint32_t expected,
			   uint32_t desired);

/* ------------------------------------------------------------------ */
/* 10. Deferred work                                                   */
/* ------------------------------------------------------------------ */
/*
 * Runs a function later in [sleepable] context: Linux workqueue (used
 * today by gmtp_mc_join_worker in input.c because ip_mc_join_group()
 * needs RTNL), Windows IoQueueWorkItem, FreeBSD taskqueue(9), Zephyr
 * k_work, a user-space event-loop thread. Invariants:
 *   W1  A work callback never runs concurrently with itself and runs in
 *       [sleepable] context.
 *   W2  cancel_sync() must not be called from the work's own callback
 *       (it would wait for itself) nor while holding a lock the callback
 *       takes. init() follows the T6 rule (once, then destroy()).
 */
typedef void (*gmtp_hal_work_fn)(gmtp_hal_work_t *work, void *arg);

/* [any] GMTP_OK or GMTP_ENOMEM (GMTP_EINVAL on a detected T6 violation). */
int gmtp_hal_work_init(gmtp_hal_work_t *work, gmtp_hal_work_fn fn,
		       void *arg);
/* [any] Queue; false if it was already queued and has not started. */
bool gmtp_hal_work_queue(gmtp_hal_work_t *work);
/* [sleepable] Dequeue and wait for a running callback (W2). */
void gmtp_hal_work_cancel_sync(gmtp_hal_work_t *work);
/* [any] Release; the work must be neither queued nor running. */
void gmtp_hal_work_destroy(gmtp_hal_work_t *work);

/* ------------------------------------------------------------------ */
/* 11. Randomness, addresses and node identity                         */
/* ------------------------------------------------------------------ */
/* [any] Cryptographically strong random bytes. Cannot fail: a port that
 * cannot seed must fail at start-up instead. */
void gmtp_hal_random_bytes(void *buf, size_t len);

/* Addresses (used in sections 11, 14 and 15). Bytes in network order. */
#define GMTP_HAL_AF_UNSPEC 0
#define GMTP_HAL_AF_INET4  4
#define GMTP_HAL_AF_INET6  6

struct gmtp_hal_addr {
	uint8_t family;     /* GMTP_HAL_AF_* */
	uint8_t reserved[3];
	uint32_t scope_id;  /* IPv6 zone / interface; 0 otherwise */
	uint8_t bytes[16];  /* IPv4 uses bytes[0..3] */
};

/*
 * [any] Initial sequence number for a new connection, unpredictable to
 * off-path attackers. Linux maps it to secure_gmtp_sequence_number()
 * (siphash of addresses and ports plus a clock, net/core/secure_seq.c);
 * other ports may use a keyed hash or gmtp_hal_random_bytes(). Ports are
 * in host byte order.
 */
uint32_t gmtp_hal_initial_seq(const struct gmtp_hal_addr *local,
			      uint16_t local_port,
			      const struct gmtp_hal_addr *remote,
			      uint16_t remote_port);

#define GMTP_HAL_NODE_ID_LEN 16 /* == GMTP_RELAY_ID_LEN in the uapi header */

/*
 * [sleepable] Stable 16-byte identity of this node (relay id). Today the
 * Linux code hashes up to ten interface MAC addresses with MD5
 * (gmtp_build_relay_id in proto.c) and falls back to random bytes; the
 * algorithm is being fixed in issue #14, so the HAL only fixes the
 * length and the stability requirement. GMTP_OK or a negative gmtp_err.
 */
int gmtp_hal_node_id(uint8_t out[GMTP_HAL_NODE_ID_LEN]);

/* ------------------------------------------------------------------ */
/* 12. Logging and assertions                                          */
/* ------------------------------------------------------------------ */
enum gmtp_hal_log_level {
	GMTP_HAL_LOG_ERR = 0,
	GMTP_HAL_LOG_WARN = 1,
	GMTP_HAL_LOG_INFO = 2,
	GMTP_HAL_LOG_DEBUG = 3
};

/*
 * [any] printf-style logging. Only C99 conversions are allowed (no Linux
 * %pI4/%pM extensions). The adapter may rate-limit or drop messages and
 * must never sleep.
 */
void gmtp_hal_log(enum gmtp_hal_log_level level, const char *fmt, ...)
	GMTP_HAL_PRINTF(2, 3);

/* [any] Report a broken invariant. Must return (WARN-like, not BUG-like)
 * on kernel ports; the core then fails the current operation. */
void gmtp_hal_assert_fail(const char *expr, const char *file, int line);

#define GMTP_HAL_ASSERT(expr) \
	((expr) ? (void)0 : gmtp_hal_assert_fail(#expr, __FILE__, __LINE__))

/* ------------------------------------------------------------------ */
/* 13. Packet buffers                                                  */
/* ------------------------------------------------------------------ */
/*
 * Opaque packet handle mapped without copies to the native buffer:
 * Linux struct sk_buff, FreeBSD struct mbuf chain, Windows NET_BUFFER(_LIST)
 * (WSK/WFP) or a contiguous buffer (user space), lwIP struct pbuf, Zephyr
 * struct net_pkt. The "data" position starts at the GMTP header on input
 * and grows to the front with push() on output.
 * A handle is either owned by the core (returned by alloc/clone/copy,
 * passed to gmtp_core_input(), or taken in a hook with
 * gmtp_hal_pkt_take()) or borrowed (the pkt argument of a hook, H3).
 * Every function in this section is [any], except that the allocating
 * ones (alloc, clone, copy, make_writable) are [sleepable] when called
 * with GMTP_HAL_ALLOC_MAY_SLEEP.
 * Invariants:
 *   P1  Only the first gmtp_hal_pkt_contig(n) bytes may be accessed through
 *       a pointer; payload beyond them is reached with copy_out/copy_in.
 *   P2  Any call to contig/push/pull/put/trim/make_writable may move the
 *       data; pointers obtained before it are invalid afterwards
 *       (pskb_may_pull, m_pullup).
 *   P3  Bytes may be written (copy_in, a contig/push/put pointer) only
 *       while they are private to the handle. All bytes of a packet from
 *       alloc() or copy() are private. A clone shares its data with the
 *       original, and a borrowed hook packet may be shared with clones the
 *       stack made (skb_cloned(), as gmtp-inter/build.c checks); before
 *       writing such a packet the core calls make_writable(n), which makes
 *       at least the first n bytes private. push() and put() on a packet
 *       that is not private fail with NULL.
 *   P4  push/put never overrun: they return NULL when headroom/tailroom
 *       is insufficient (Linux skb_push would BUG instead).
 *   P5  The control block (cb) belongs to the core only while the core
 *       owns the handle. clone() and copy() copy the CB bytes of the
 *       source (Linux __copy_skb_header() copies skb->cb in both); take()
 *       and alloc() start with a zeroed CB. For a borrowed packet cb()
 *       returns NULL (on Linux skb->cb still holds the IP layer's
 *       control block in a hook; see H4).
 */
typedef struct gmtp_hal_pkt gmtp_hal_pkt_t;

#define GMTP_HAL_PKT_CB_SIZE 32 /* core-private control block per packet */

/* Allocate a packet with headroom bytes in front and len bytes of data.
 * NULL on failure, including when headroom + len overflows size_t. */
gmtp_hal_pkt_t *gmtp_hal_pkt_alloc(size_t headroom, size_t len,
				   unsigned int flags /* GMTP_HAL_ALLOC_* */);
/* Free an owned packet. NULL is a no-op. Never on a borrowed packet. */
void gmtp_hal_pkt_free(gmtp_hal_pkt_t *pkt);
/* New owned handle sharing the data (P3), CB copied (P5). */
gmtp_hal_pkt_t *gmtp_hal_pkt_clone(gmtp_hal_pkt_t *pkt, unsigned int flags);
/* New owned handle with private data and the same headroom, CB copied. */
gmtp_hal_pkt_t *gmtp_hal_pkt_copy(const gmtp_hal_pkt_t *pkt,
				  unsigned int flags);
/*
 * Make the first n bytes contiguous and private (P3) and return them, or
 * NULL (GMTP_ENOMEM-like failure or n > len; the packet is unchanged and
 * still valid). Linux: skb_ensure_writable() or pskb_expand_head() as in
 * gmtp-inter/build.c; FreeBSD: m_unshare() + m_pullup(); WFP: the
 * adapter works on a clone it will inject (H5); lwIP: pbuf_clone() when
 * the pbuf is referenced more than once.
 */
uint8_t *gmtp_hal_pkt_make_writable(gmtp_hal_pkt_t *pkt, size_t n,
				    unsigned int flags);
/*
 * Inside a hook only: take ownership of the borrowed pkt. The CB becomes
 * available and is zeroed. After take() the hook MUST return
 * GMTP_HAL_CONSUMED (H3). Returns GMTP_OK, or GMTP_EINVAL if pkt is not the
 * packet borrowed by the running hook.
 */
int gmtp_hal_pkt_take(gmtp_hal_pkt_t *pkt);

size_t gmtp_hal_pkt_len(const gmtp_hal_pkt_t *pkt);
size_t gmtp_hal_pkt_headroom(const gmtp_hal_pkt_t *pkt);
size_t gmtp_hal_pkt_tailroom(const gmtp_hal_pkt_t *pkt);

/* Make the first n bytes contiguous (read access) and return them, or
 * NULL. */
uint8_t *gmtp_hal_pkt_contig(gmtp_hal_pkt_t *pkt, size_t n);
uint8_t *gmtp_hal_pkt_push(gmtp_hal_pkt_t *pkt, size_t n); /* prepend */
uint8_t *gmtp_hal_pkt_pull(gmtp_hal_pkt_t *pkt, size_t n); /* strip front */
uint8_t *gmtp_hal_pkt_put(gmtp_hal_pkt_t *pkt, size_t n);  /* append */
int gmtp_hal_pkt_trim(gmtp_hal_pkt_t *pkt, size_t len);    /* cut to len */

/* GMTP_OK or GMTP_EINVAL (out of bounds; copy_in also on non-private bytes). */
int gmtp_hal_pkt_copy_out(const gmtp_hal_pkt_t *pkt, size_t offset,
			  void *dst, size_t len);
int gmtp_hal_pkt_copy_in(gmtp_hal_pkt_t *pkt, size_t offset,
			 const void *src, size_t len);

/* GMTP_HAL_PKT_CB_SIZE bytes owned by the core (P5), or NULL when the
 * packet is borrowed. */
void *gmtp_hal_pkt_cb(gmtp_hal_pkt_t *pkt);

/*
 * Internet checksum (RFC 1071), computed by the adapter so it can use
 * native code (skb_checksum()/csum_partial() on Linux, in_cksum on
 * FreeBSD). The GMTP v1 header has no checksum field; checksum rules for
 * GMTP over UDP are set by #62.
 *   C1  gmtp_hal_csum_t is an opaque partial sum in an adapter-defined
 *       representation. The core only starts from GMTP_HAL_CSUM_INIT,
 *       passes results back to these functions and folds them; it never
 *       compares, shifts, stores or transmits a partial sum.
 *   C2  Chaining is exact for any offsets and lengths: the result of
 *       successive calls equals the sum over the concatenation of all the
 *       byte ranges in call order, also when a range has an odd length or
 *       starts at an odd offset (the adapter records the byte parity in
 *       the partial sum; Linux uses csum_block_add() for odd positions).
 *   C3  gmtp_hal_csum_fold() returns the 16-bit one's-complement sum of
 *       that concatenation read as big-endian 16-bit words (an odd final
 *       byte is the high byte of a zero-padded word), as a host integer.
 *       The on-wire checksum field is the bitwise complement of this
 *       value, written most significant byte first.
 * All three functions are [any].
 */
typedef uint64_t gmtp_hal_csum_t;
#define GMTP_HAL_CSUM_INIT ((gmtp_hal_csum_t)0)

gmtp_hal_csum_t gmtp_hal_pkt_csum(const gmtp_hal_pkt_t *pkt, size_t offset,
				  size_t len, gmtp_hal_csum_t sum);
gmtp_hal_csum_t gmtp_hal_csum_buf(const void *buf, size_t len,
				  gmtp_hal_csum_t sum);
uint16_t gmtp_hal_csum_fold(gmtp_hal_csum_t sum);

/* ------------------------------------------------------------------ */
/* 14. Transports: packet TX/RX, routes, multicast, on-path hooks      */
/* ------------------------------------------------------------------ */
enum gmtp_hal_tp_kind {
	GMTP_HAL_TP_IP_RAW = 1, /* native IP protocol (100, or 254 compat) */
	GMTP_HAL_TP_UDP = 2,    /* GMTP over UDP, docs/spec/gmtp-over-udp.md */
	/*
	 * One GMTP packet per message of an established datagram channel
	 * to a gateway (WebTransport datagram, WebRTC DataChannel message,
	 * WebSocket frame; docs/web-browser-gmtp.md, #115-#118). No
	 * multicast, no on-path hooks; addresses identify the channel.
	 */
	GMTP_HAL_TP_DATAGRAM = 3
};

#define GMTP_HAL_TP_CAP_MCAST        (1u << 0) /* mcast_join/leave work */
#define GMTP_HAL_TP_CAP_ONPATH_HOOKS (1u << 1) /* hook_register works */
#define GMTP_HAL_TP_CAP_NONLOCAL_SRC (1u << 2) /* may send with foreign src */
#define GMTP_HAL_TP_CAP_IPV6         (1u << 3)
#define GMTP_HAL_TP_CAP_CSUM_OFFLOAD (1u << 4) /* TX csum by NIC/stack */
#define GMTP_HAL_TP_CAP_L2_REUSE     (1u << 5) /* honours tx_meta.ref_pkt */
#define GMTP_HAL_TP_CAP_HOOK_REWRITE (1u << 6) /* honours PASS_REWRITTEN */
#define GMTP_HAL_TP_CAP_ECN          (1u << 7) /* read and set IP ECN bits */

/* Receive metadata, filled by the adapter for every input packet. */
#define GMTP_HAL_RX_F_CSUM_OK   (1u << 0) /* lower layer verified checksum */
#define GMTP_HAL_RX_F_MCAST     (1u << 1) /* received on a multicast group */
#define GMTP_HAL_RX_F_LOCAL_DST (1u << 2) /* destined to this host */

struct gmtp_hal_rx_meta {
	struct gmtp_hal_addr src;
	struct gmtp_hal_addr dst;
	uint16_t encap_sport;  /* UDP ports for GMTP over UDP, else 0 */
	uint16_t encap_dport;
	uint8_t ip_proto;      /* 100, 254 (compat) or 17 (UDP) */
	uint8_t ttl;           /* IPv4 TTL / IPv6 hop limit, 0 if unknown */
	uint8_t ecn;           /* 2-bit IP ECN, 0 if unknown (HAL 0.3) */
	uint8_t reserved;
	uint32_t ifindex;      /* ingress interface, 0 if unknown */
	uint32_t flags;        /* GMTP_HAL_RX_F_* */
	uint64_t rx_time_ns;   /* gmtp_hal_now_ns() at reception */
};

/* Link-layer reuse for relays (gmtp-inter/build.c FORWARD/BACKWARD/LOCAL). */
enum gmtp_hal_tx_dir {
	GMTP_HAL_TX_DIR_ROUTE = 0, /* normal routed output */
	GMTP_HAL_TX_DIR_FORWARD,   /* same next hop as ref_pkt's destination */
	GMTP_HAL_TX_DIR_BACKWARD,  /* back to ref_pkt's link-layer source */
	GMTP_HAL_TX_DIR_LOCAL      /* loop to the local host */
};

/* Longest link-layer address a hook or tx() can read or write (Ethernet: 6). */
#define GMTP_HAL_LLADDR_MAX 8

#define GMTP_HAL_TX_F_NONLOCAL_SRC (1u << 0) /* keep src (relay rewrite) */
#define GMTP_HAL_TX_F_CSUM_PARTIAL (1u << 1) /* let offload finish csum */
#define GMTP_HAL_TX_F_MCAST        (1u << 2)
/* Link-layer destination := l2_dst[0..l2_len-1] (needs TP_CAP_L2_REUSE);
 * gmtp-inter/output-inter.c:179,367 send a copy to relay->mac_addr. */
#define GMTP_HAL_TX_F_L2_DST       (1u << 3)
#define GMTP_HAL_TX_F_ECN          (1u << 4) /* tx_meta.ecn is set */

struct gmtp_hal_tx_meta {
	struct gmtp_hal_addr src;   /* AF_UNSPEC: chosen by the route */
	struct gmtp_hal_addr dst;
	uint16_t encap_sport;       /* UDP only */
	uint16_t encap_dport;
	uint8_t ttl;                /* 0: port default */
	uint8_t dir;                /* enum gmtp_hal_tx_dir */
	uint8_t ecn;                /* IP ECN bits when TX_F_ECN is set */
	uint8_t reserved;
	uint32_t ifindex;           /* 0: chosen by the route */
	uint32_t flags;             /* GMTP_HAL_TX_F_* */
	uint8_t l2_len;             /* TX_F_L2_DST: 1..GMTP_HAL_LLADDR_MAX */
	uint8_t l2_dst[GMTP_HAL_LLADDR_MAX];
	/*
	 * For dir != ROUTE, else NULL. Borrowed for the duration of tx()
	 * only: the adapter reads the link-layer data it needs before tx()
	 * returns and keeps no pointer to ref_pkt. ref_pkt may be the packet
	 * being sent (tx() then reads it before consuming it); otherwise the
	 * caller still owns ref_pkt after tx() and may read or free it.
	 */
	const gmtp_hal_pkt_t *ref_pkt;
};

struct gmtp_hal_route {
	struct gmtp_hal_addr src;   /* source address the route selects */
	uint32_t ifindex;
	uint32_t mtu;               /* path MTU at the IP layer, bytes */
};

enum gmtp_hal_hook_point {      /* Linux netfilter equivalents */
	GMTP_HAL_HOOK_PRE_ROUTING = 0,  /* NF_INET_PRE_ROUTING */
	GMTP_HAL_HOOK_LOCAL_IN = 1,     /* NF_INET_LOCAL_IN */
	GMTP_HAL_HOOK_LOCAL_OUT = 2,    /* NF_INET_LOCAL_OUT */
	GMTP_HAL_HOOK_POST_ROUTING = 3  /* NF_INET_POST_ROUTING */
};
#define GMTP_HAL_HOOK_MASK(p) (1u << (p))

enum gmtp_hal_verdict {
	GMTP_HAL_PASS = 0,     /* NF_ACCEPT, PFIL_PASS, FWP_ACTION_PERMIT */
	GMTP_HAL_DROP = 1,     /* NF_DROP, PFIL_DROPPED; adapter frees pkt */
	GMTP_HAL_CONSUMED = 2, /* NF_STOLEN, PFIL_CONSUMED, WFP absorb;
				* the core took pkt with gmtp_hal_pkt_take() */
	GMTP_HAL_PASS_REWRITTEN = 3, /* apply gmtp_hal_hook_out, then PASS */
	/*
	 * Apply gmtp_hal_hook_out (if any rewrite is set), then call the same
	 * hook again with the same packet and the same hook_meta (H2, H6).
	 * Replaces NF_REPEAT of gmtp-inter/output-inter.c. The adapter loops
	 * itself: current mainline nf_hook_slow() has no NF_REPEAT case
	 * (WARN_ON_ONCE, the packet is neither passed nor freed), so the
	 * Linux adapter must not return NF_REPEAT to the stack. The core
	 * must end every repetition chain with another verdict (H6).
	 */
	GMTP_HAL_REPEAT = 4
};

/* Most consecutive GMTP_HAL_REPEAT verdicts for one packet at one hook. */
#define GMTP_HAL_REPEAT_MAX 16

/*
 * Metadata of a hooked packet. Unlike rx_meta it describes a packet in
 * transit through the stack, so some fields exist only at some hook
 * points; a field is meaningful only when its GMTP_HAL_HM_V_* bit is set
 * in valid. src, dst and ip_proto are always valid.
 *   ifindex_in   PRE_ROUTING, LOCAL_IN
 *   ifindex_out  POST_ROUTING (LOCAL_OUT when the port knows it)
 *   ttl          every point where the IP header is visible
 *   encap ports  UDP transports
 *   L2           a link-layer header is attached (PRE_ROUTING/LOCAL_IN on
 *                Ethernet), so GMTP_HAL_RW_L2 can be honoured; l2_len,
 *                l2_src and l2_dst hold the frame's link-layer addresses
 *                (input-inter.c stores eth->h_source of REQUEST, REGISTER
 *                and ROUTE_NOTIFY frames and later sends to it)
 */
#define GMTP_HAL_HM_V_TTL         (1u << 0)
#define GMTP_HAL_HM_V_IFINDEX_IN  (1u << 1)
#define GMTP_HAL_HM_V_IFINDEX_OUT (1u << 2)
#define GMTP_HAL_HM_V_ENCAP       (1u << 3)
#define GMTP_HAL_HM_V_L2          (1u << 4)

struct gmtp_hal_hook_meta {
	struct gmtp_hal_addr src;
	struct gmtp_hal_addr dst;
	uint16_t encap_sport;
	uint16_t encap_dport;
	uint8_t ip_proto;
	uint8_t ttl;
	uint16_t valid;        /* GMTP_HAL_HM_V_* */
	uint32_t ifindex_in;
	uint32_t ifindex_out;
	uint32_t flags;        /* GMTP_HAL_RX_F_MCAST, _LOCAL_DST if known */
	uint8_t l2_len;        /* valid with HM_V_L2: bytes used below */
	uint8_t l2_src[GMTP_HAL_LLADDR_MAX];
	uint8_t l2_dst[GMTP_HAL_LLADDR_MAX];
	uint8_t ecn;           /* 2-bit IP ECN, 0 if unknown (HAL 0.3) */
	uint8_t reserved[3];
};

/*
 * In-place rewrite requested with GMTP_HAL_PASS_REWRITTEN (or REPEAT).
 * Today the relay rewrites hooked packets and lets them continue
 * (gmtp-inter/{input,output}-inter.c); the mutations it performs are:
 *   IP source address     iph->saddr := entry->my_addr, also
 *                         swap(saddr, daddr)               RW_SRC_ADDR+DST
 *   IP destination        iph->daddr := client/channel addr RW_DST_ADDR
 *   IP TTL                iph->ttl := 64                    RW_TTL
 *   L2 source             h_source := h_dest                L2_SRC_FROM_DST
 *   L2 destination        h_dest := stored MAC              L2_SET_DST
 *   egress device         skb->dev := entry->dev_out        RW_OIF
 *   GMTP dport, sport...  the core's own bytes (below)
 * Changes to GMTP header bytes are made by the core itself after
 * gmtp_hal_pkt_make_writable(); changes to headers the core does not own
 * (IP, UDP, link layer, device) are described here and applied by the
 * adapter, which then derives the IP total length (and UDP length) from the
 * packet handle's length (the core may have changed it with put/trim),
 * fixes the IP header checksum and the UDP checksum of an encapsulated
 * packet, and continues as for PASS. Fields are read only when their
 * GMTP_HAL_RW_* bit is set; the struct is zeroed before every call.
 * Not covered in 0.2: reading the interface's own link-layer address
 * (skb->dev->dev_addr, input-inter.c:481, output-inter.c:37).
 */
#define GMTP_HAL_RW_DST_ADDR    (1u << 0) /* IP destination := dst */
#define GMTP_HAL_RW_TTL         (1u << 1) /* IPv4 TTL / hop limit := ttl */
#define GMTP_HAL_RW_ENCAP_DPORT (1u << 2) /* UDP dst port := encap_dport */
#define GMTP_HAL_RW_L2          (1u << 3) /* apply l2 (needs HM_V_L2) */
#define GMTP_HAL_RW_SRC_ADDR    (1u << 4) /* IP source := src */
#define GMTP_HAL_RW_OIF         (1u << 5) /* egress device := ifindex_out */

enum gmtp_hal_l2_action {
	GMTP_HAL_L2_KEEP = 0,         /* leave the link-layer header alone */
	GMTP_HAL_L2_SRC_FROM_DST = 1, /* source := destination address, as
				       * input-inter.c does with
				       * ether_addr_copy(h_source, h_dest) */
	GMTP_HAL_L2_SWAP = 2,         /* swap source and destination
				       * (send back to the link-layer peer) */
	GMTP_HAL_L2_SET_DST = 3       /* destination := l2_dst[0..l2_len-1],
				       * a stored address, as in
				       * ether_addr_copy(eth->h_dest,
				       * entry->request_mac_addr) */
};

struct gmtp_hal_hook_out {
	uint32_t rewrite;      /* GMTP_HAL_RW_*; zeroed before the call */
	uint8_t ttl;
	uint8_t l2;            /* enum gmtp_hal_l2_action */
	uint16_t encap_dport;
	struct gmtp_hal_addr dst;
	struct gmtp_hal_addr src;      /* RW_SRC_ADDR; same family as meta */
	uint32_t ifindex_out;          /* RW_OIF; nonzero */
	uint8_t l2_len;                /* L2_SET_DST: 1..GMTP_HAL_LLADDR_MAX */
	uint8_t l2_dst[GMTP_HAL_LLADDR_MAX];
};

/*
 * [atomic] On-path hook; pkt's data starts at the GMTP header.
 * Invariants:
 *   H1  hook_unregister() is a synchronisation point: when it returns, no
 *       invocation of that fn/arg is running and none will start. It is
 *       [sleepable] and must not be called from a hook. (Linux: the
 *       adapter makes sure nf_unregister_net_hook() waits for running
 *       hooks, adding synchronize_net() if needed; verified in #71.)
 *   H2  meta is valid only during the call and only for the fields whose
 *       valid bit is set; the core copies what it needs.
 *   H3  pkt is borrowed (also across REPEAT). PASS, PASS_REWRITTEN and
 *       DROP leave ownership
 *       with the adapter (which frees the packet on DROP): the core must
 *       not free, send, queue or keep pkt or any pointer into it after
 *       returning; to keep data it uses copy_out(), copy() or clone()
 *       (new owned handles). To keep pkt itself the hook calls
 *       gmtp_hal_pkt_take(pkt) and must then return CONSUMED; it may
 *       send or free the packet before returning.
 *   H4  The CB is not available for a borrowed packet (P5). On Linux the
 *       hook's skb->cb holds the IP control block (IPCB) that the stack
 *       still uses after NF_ACCEPT, so today's write of
 *       GMTP_SKB_CB(skb)->jumped in a hook (input-inter.c) moves to core
 *       state or happens after take(). The Linux adapter keeps the core
 *       CB after the IP layer's part of skb->cb, or in side storage if
 *       it does not fit (decided in #71).
 *   H5  PASS_REWRITTEN (and a REPEAT that carries a rewrite) needs
 *       GMTP_HAL_TP_CAP_HOOK_REWRITE. A port that cannot modify a packet
 *       in transit (Windows WFP) implements it by cloning, rewriting and
 *       re-injecting the clone, then absorbing the original
 *       (FWPS_CLASSIFY_OUT_FLAG_ABSORB). Which hook points honour a flag
 *       is an adapter duty, recorded in #71: RW_L2 needs a link-layer
 *       header (HM_V_L2, typically PRE_ROUTING/LOCAL_IN on Ethernet);
 *       RW_OIF does not need HM_V_IFINDEX_OUT (it sets a new egress
 *       device) and on Linux is reliable at POST_ROUTING / LOCAL_OUT;
 *       at PRE_ROUTING (today input-inter.c:769) routing may replace
 *       skb->dev. RW_SRC_ADDR and RW_DST_ADDR need a visible IP header
 *       (every current hook point).
 *   H6  REPEAT calls the same hook again with the same, still borrowed,
 *       packet (after applying out, if any) and the same hook_meta
 *       snapshot taken at hook entry: meta is not re-derived from the
 *       rewritten packet. The core MUST NOT read src, dst, ttl,
 *       ifindex_out or L2 fields from meta after it has requested a
 *       rewrite of those fields; it uses the values it wrote in out.
 *       The hook MUST return another verdict within
 *       GMTP_HAL_REPEAT_MAX repetitions. If it does not, the adapter
 *       stops looping, reports a contract breach if it can, and
 *       continues as PASS (the packet is neither dropped nor leaked).
 *       The core drains a buffered-packet queue in an internal loop
 *       (output-inter.c:399-411 today returns NF_REPEAT once per
 *       queued packet, which can exceed 16); REPEAT is only for
 *       running the hook again on the same packet, as the state-only
 *       case at output-inter.c:391 does.
 */
typedef enum gmtp_hal_verdict (*gmtp_hal_hook_fn)(
	void *arg, enum gmtp_hal_hook_point point, gmtp_hal_pkt_t *pkt,
	const struct gmtp_hal_hook_meta *meta, struct gmtp_hal_hook_out *out);

struct gmtp_hal_transport_ops {
	uint32_t version;  /* GMTP_HAL_VERSION the table was built against */
	uint32_t size;     /* sizeof(struct gmtp_hal_transport_ops) */
	uint32_t kind;     /* enum gmtp_hal_tp_kind */
	uint32_t caps;     /* GMTP_HAL_TP_CAP_* */
	const char *name;  /* "linux-ip", "posix-udp", "wsk", ... */

	/* [any] Bytes the transport prepends in front of the GMTP header
	 * (IP + link layer, or IP + UDP + encapsulation header). */
	size_t (*tx_headroom)(void *tp);
	/* [atomic] Send; consumes pkt (data at the GMTP header). */
	int (*tx)(void *tp, gmtp_hal_pkt_t *pkt,
		  const struct gmtp_hal_tx_meta *meta);
	/* [atomic] Route lookup for dst (ip_route_output_flow today). */
	int (*route_lookup)(void *tp, const struct gmtp_hal_addr *dst,
			    struct gmtp_hal_route *out);
	/* [atomic] Primary address of an interface (gmtp_dev_ip today). */
	int (*iface_addr)(void *tp, uint32_t ifindex, uint8_t family,
			  struct gmtp_hal_addr *out);
	/* [sleepable] Multicast membership; NULL if no TP_CAP_MCAST. */
	int (*mcast_join)(void *tp, const struct gmtp_hal_addr *group,
			  uint32_t ifindex);
	/* [sleepable] */
	int (*mcast_leave)(void *tp, const struct gmtp_hal_addr *group,
			   uint32_t ifindex);
	/* [sleepable] On-path hooks; NULL if no TP_CAP_ONPATH_HOOKS. */
	int (*hook_register)(void *tp, uint32_t point_mask,
			     gmtp_hal_hook_fn fn, void *arg);
	/* [sleepable] H1. */
	void (*hook_unregister)(void *tp, gmtp_hal_hook_fn fn, void *arg);
};

/* ------------------------------------------------------------------ */
/* 15. Socket upcalls (core -> OS socket layer)                        */
/* ------------------------------------------------------------------ */
/*
 * Connection states reported by state_change(). Same set and meaning as
 * enum gmtp_state in include/linux/gmtp.h of the kernel patches, minus
 * the kernel-internal GMTP_NEW_SYN_RECV request-socket state; the
 * Linux adapter maps them to those values (which alias TCP_* states),
 * other ports to their socket layer's states.
 */
enum gmtp_hal_sock_state {
	GMTP_HAL_SK_CLOSED = 0,
	GMTP_HAL_SK_LISTEN = 1,
	GMTP_HAL_SK_REQUESTING = 2,      /* client sent REQUEST */
	GMTP_HAL_SK_REQUEST_RECV = 3,
	GMTP_HAL_SK_OPEN = 4,
	GMTP_HAL_SK_ACTIVE_CLOSEREQ = 5,
	GMTP_HAL_SK_PASSIVE_CLOSE = 6,   /* received a CLOSE */
	GMTP_HAL_SK_CLOSING = 7,
	GMTP_HAL_SK_TIME_WAIT = 8,
	GMTP_HAL_SK_DELEGATED = 9
};

/*
 * One table per OS socket flavour, one sk cookie per connection. The
 * connection state lives in the core; the OS object (struct sock, WSK
 * socket, libgmtp handle, Zephyr net_context) wraps it. Every member is
 * [atomic].
 * Invariants:
 *   S1  Per-connection serialization is the adapter's job. Every core
 *       entry for a connection (packet input, timer, application call)
 *       runs between enter() and exit().
 *   S2  enter() returns GMTP_EBUSY when the connection is owned by
 *       another context and the caller must not wait (Linux:
 *       bh_lock_sock() + sock_owned_by_user(), as in timer.c). Timer
 *       code then re-arms itself (50 ms today: HZ / 20 in timer.c).
 *   S3  Upcalls other than enter() are made only between enter() and
 *       exit() and never while a core-global HAL lock is held (L2).
 */
struct gmtp_hal_sock_ops {
	uint32_t version;  /* GMTP_HAL_VERSION */
	uint32_t size;     /* sizeof(struct gmtp_hal_sock_ops) */

	int (*enter)(void *sk);             /* [atomic] GMTP_OK or GMTP_EBUSY */
	void (*exit)(void *sk);             /* [atomic] */
	/* [atomic] Queue payload for the application; consumes pkt. Data
	 * starts at the payload. GMTP_ENOBUFS when the buffer is full. */
	int (*deliver)(void *sk, gmtp_hal_pkt_t *pkt);
	void (*readable)(void *sk);         /* [atomic] sk_data_ready */
	void (*writable)(void *sk);         /* [atomic] gmtp_write_space */
	/* [atomic] enum gmtp_hal_sock_state */
	void (*state_change)(void *sk, enum gmtp_hal_sock_state new_state);
	void (*error)(void *sk, int err);   /* [atomic] enum gmtp_err */
};

#ifdef __cplusplus
}
#endif

#endif /* GMTP_HAL_H */
