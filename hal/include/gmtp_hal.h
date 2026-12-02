/* SPDX-License-Identifier: GPL-2.0-only */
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
 * Status: HAL contract 0.1 (draft until the ADR is merged). A 0.x major
 * version means the contract may still change without compatibility.
 *
 * Rules that apply to every declaration below:
 *   - C11 (ISO/IEC 9899:2011). The header must compile on its own with
 *     -std=c11 -ffreestanding -Wall -Wextra -Werror (GCC and Clang) and
 *     with MSVC /std:c11. No VLAs, no bitfields, no floating point.
 *   - Context tags. [any]: callable from any context, never sleeps.
 *     [atomic]: callable from atomic context (Linux softirq/BH, Windows
 *     DISPATCH_LEVEL, FreeBSD callout/netisr, RTOS ISR-deferred thread);
 *     never sleeps. [sleepable]: only from a context that may block
 *     (Linux process context, Windows PASSIVE_LEVEL, user-space thread).
 *   - Errors are 0 or a negative enum gmtp_err value; adapters translate
 *     errno/NTSTATUS/etc. to these codes. Functions returning pointers
 *     return NULL on failure.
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
 *                              nor hosted C (FreeBSD KLD, Windows WSK).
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

#define GMTP_HAL_STATIC_ASSERT(expr, msg) _Static_assert(expr, msg)

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* 2. Versioning                                                       */
/* ------------------------------------------------------------------ */
#define GMTP_HAL_VERSION_MAJOR 0
#define GMTP_HAL_VERSION_MINOR 1
#define GMTP_HAL_VERSION \
	((uint32_t)((GMTP_HAL_VERSION_MAJOR << 16) | GMTP_HAL_VERSION_MINOR))

/*
 * [any] Version of the contract the adapter implements. The core refuses
 * to start (GMTP_ENOTSUP) when the major number differs from the one it
 * was compiled against, or when the adapter's minor number is lower.
 */
uint32_t gmtp_hal_version(void);

/* ------------------------------------------------------------------ */
/* 3. Error model                                                      */
/* ------------------------------------------------------------------ */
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
 * is arbitrary (boot on most ports). On-wire 32-bit millisecond
 * timestamps (today jiffies_to_msecs(jiffies) in output.c) are derived by
 * the core with gmtp_hal_now_ms32() and wrap modulo 2^32.
 */
uint64_t gmtp_hal_now_ns(void);

/* [any] gmtp_hal_now_ns() / 1e6 truncated to 32 bits (on-wire stamps). */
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
 *       the connection with gmtp_hal_sock_ops.enter() (section 13).
 *   T3  arm() on a pending timer moves its expiry (mod_timer semantics).
 *   T4  cancel_sync() must not be called from the timer's own callback
 *       nor while holding any lock the callback takes.
 *   T5  Expiry is never early; it may be late by the port's timer
 *       granularity (one jiffy on Linux, one tick on RTOS).
 */
typedef void (*gmtp_hal_timer_fn)(gmtp_hal_timer_t *timer, void *arg);

/* [any] Prepare an embedded timer. Returns 0 or GMTP_ENOMEM. */
int gmtp_hal_timer_init(gmtp_hal_timer_t *timer, gmtp_hal_timer_fn fn,
			void *arg);
/* [any] (Re-)arm to fire delay_ns from now. */
void gmtp_hal_timer_arm(gmtp_hal_timer_t *timer, uint64_t delay_ns);
/* [any] Deactivate; true if it was pending. Does not wait (timer_delete). */
bool gmtp_hal_timer_cancel(gmtp_hal_timer_t *timer);
/* [sleepable or atomic per T4] Deactivate and wait for a running callback
 * to finish (timer_delete_sync). */
void gmtp_hal_timer_cancel_sync(gmtp_hal_timer_t *timer);
/* [any] true if armed and not yet fired. */
bool gmtp_hal_timer_pending(const gmtp_hal_timer_t *timer);
/* [any] Release native resources; the timer must be cancelled (sync). */
void gmtp_hal_timer_destroy(gmtp_hal_timer_t *timer);

/* ------------------------------------------------------------------ */
/* 8. Memory                                                           */
/* ------------------------------------------------------------------ */
#define GMTP_HAL_ALLOC_MAY_SLEEP (1u << 0) /* GFP_KERNEL-like; [sleepable] */
#define GMTP_HAL_ALLOC_ZERO      (1u << 1) /* zero-fill */
/* flags == 0 means "must not sleep" (GFP_ATOMIC-like), usable [atomic]. */

/*
 * Memory returned is aligned for any of the C types used by the core
 * (at least alignof(uint64_t) and alignof(void *)). Allocation may fail;
 * the core handles NULL on every call. There is no realloc.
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
/* [sleepable] */
gmtp_hal_cache_t *gmtp_hal_cache_create(const char *name, size_t obj_size);
void gmtp_hal_cache_destroy(gmtp_hal_cache_t *cache); /* [sleepable] */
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
int gmtp_hal_lock_init(gmtp_hal_lock_t *lock);   /* [any] 0 or ENOMEM */
void gmtp_hal_lock_destroy(gmtp_hal_lock_t *lock);
void gmtp_hal_lock(gmtp_hal_lock_t *lock);       /* [atomic] */
void gmtp_hal_unlock(gmtp_hal_lock_t *lock);     /* [atomic] */

/*
 * 32-bit atomic counters for statistics and reference counts. Sequentially
 * consistent. Kept as functions because MSVC's C11 mode has no conforming
 * <stdatomic.h> and the Linux kernel has its own atomic_t.
 */
typedef struct gmtp_hal_atomic32 {
	volatile uint32_t value; /* accessed only through the functions */
} gmtp_hal_atomic32_t;

uint32_t gmtp_hal_atomic32_load(const gmtp_hal_atomic32_t *a);   /* [any] */
void gmtp_hal_atomic32_store(gmtp_hal_atomic32_t *a, uint32_t v);
/* Adds delta (two's complement) and returns the new value. */
uint32_t gmtp_hal_atomic32_add(gmtp_hal_atomic32_t *a, uint32_t delta);
/* Returns true and stores desired if *a == expected. */
bool gmtp_hal_atomic32_cas(gmtp_hal_atomic32_t *a, uint32_t expected,
			   uint32_t desired);

/* ------------------------------------------------------------------ */
/* 10. Deferred work                                                   */
/* ------------------------------------------------------------------ */
/*
 * Runs a function later in [sleepable] context: Linux workqueue (used
 * today by gmtp_mc_join_worker in input.c because ip_mc_join_group()
 * needs RTNL), Windows IoQueueWorkItem, FreeBSD taskqueue(9), Zephyr
 * k_work, a user-space event-loop thread.
 */
typedef void (*gmtp_hal_work_fn)(gmtp_hal_work_t *work, void *arg);

int gmtp_hal_work_init(gmtp_hal_work_t *work, gmtp_hal_work_fn fn,
		       void *arg); /* [any] */
/* [any] Queue; false if it was already queued and has not started. */
bool gmtp_hal_work_queue(gmtp_hal_work_t *work);
void gmtp_hal_work_cancel_sync(gmtp_hal_work_t *work); /* [sleepable] */
void gmtp_hal_work_destroy(gmtp_hal_work_t *work);

/* ------------------------------------------------------------------ */
/* 11. Randomness and node identity                                    */
/* ------------------------------------------------------------------ */
/* [any] Cryptographically strong random bytes. Cannot fail: a port that
 * cannot seed must fail at start-up instead. */
void gmtp_hal_random_bytes(void *buf, size_t len);

/* Addresses (also used by sections 12-13). Bytes in network order. */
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
 * length and the stability requirement.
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
 * Invariants:
 *   P1  Only the first gmtp_hal_pkt_contig(n) bytes may be accessed through
 *       a pointer; payload beyond them is reached with copy_out/copy_in.
 *   P2  Any call to contig/push/pull/put/trim may move the data; pointers
 *       obtained before it are invalid afterwards (pskb_may_pull, m_pullup).
 *   P3  A clone shares payload with its original and is read-only; use
 *       gmtp_hal_pkt_copy() before writing.
 *   P4  push/put never overrun: they return NULL when headroom/tailroom
 *       is insufficient (Linux skb_push would BUG instead).
 */
typedef struct gmtp_hal_pkt gmtp_hal_pkt_t;

#define GMTP_HAL_PKT_CB_SIZE 32 /* core-private control block per packet */

/* Allocate a packet with headroom bytes in front and len bytes of data. */
gmtp_hal_pkt_t *gmtp_hal_pkt_alloc(size_t headroom, size_t len,
				   unsigned int flags /* GMTP_HAL_ALLOC_* */);
void gmtp_hal_pkt_free(gmtp_hal_pkt_t *pkt);                     /* [any] */
gmtp_hal_pkt_t *gmtp_hal_pkt_clone(gmtp_hal_pkt_t *pkt, unsigned int flags);
gmtp_hal_pkt_t *gmtp_hal_pkt_copy(const gmtp_hal_pkt_t *pkt,
				  unsigned int flags);

size_t gmtp_hal_pkt_len(const gmtp_hal_pkt_t *pkt);              /* [any] */
size_t gmtp_hal_pkt_headroom(const gmtp_hal_pkt_t *pkt);
size_t gmtp_hal_pkt_tailroom(const gmtp_hal_pkt_t *pkt);

/* [any] Make the first n bytes contiguous and return them, or NULL. */
uint8_t *gmtp_hal_pkt_contig(gmtp_hal_pkt_t *pkt, size_t n);
uint8_t *gmtp_hal_pkt_push(gmtp_hal_pkt_t *pkt, size_t n); /* prepend */
uint8_t *gmtp_hal_pkt_pull(gmtp_hal_pkt_t *pkt, size_t n); /* strip front */
uint8_t *gmtp_hal_pkt_put(gmtp_hal_pkt_t *pkt, size_t n);  /* append */
int gmtp_hal_pkt_trim(gmtp_hal_pkt_t *pkt, size_t len);    /* cut to len */

int gmtp_hal_pkt_copy_out(const gmtp_hal_pkt_t *pkt, size_t offset,
			  void *dst, size_t len);
int gmtp_hal_pkt_copy_in(gmtp_hal_pkt_t *pkt, size_t offset,
			 const void *src, size_t len);

/* [any] GMTP_HAL_PKT_CB_SIZE bytes owned by the core (today skb->cb). */
void *gmtp_hal_pkt_cb(gmtp_hal_pkt_t *pkt);

/*
 * [any] 32-bit one's-complement partial sum (RFC 1071) of len bytes at
 * offset, added to sum; may use accelerated native code (skb_checksum on
 * Linux, used today in gmtp_check_packet). The GMTP header itself has no
 * checksum field today; checksum rules for GMTP over UDP are set by #62.
 */
uint32_t gmtp_hal_pkt_csum(const gmtp_hal_pkt_t *pkt, size_t offset,
			   size_t len, uint32_t sum);

/* ------------------------------------------------------------------ */
/* 14. Transports: packet TX/RX, routes, multicast, on-path hooks      */
/* ------------------------------------------------------------------ */
enum gmtp_hal_tp_kind {
	GMTP_HAL_TP_IP_RAW = 1, /* native IP protocol (100, or 254 compat) */
	GMTP_HAL_TP_UDP = 2     /* GMTP over UDP, docs/spec/gmtp-over-udp.md */
};

#define GMTP_HAL_TP_CAP_MCAST        (1u << 0) /* mcast_join/leave work */
#define GMTP_HAL_TP_CAP_ONPATH_HOOKS (1u << 1) /* hook_register works */
#define GMTP_HAL_TP_CAP_NONLOCAL_SRC (1u << 2) /* may send with foreign src */
#define GMTP_HAL_TP_CAP_IPV6         (1u << 3)
#define GMTP_HAL_TP_CAP_CSUM_OFFLOAD (1u << 4) /* TX csum by NIC/stack */
#define GMTP_HAL_TP_CAP_L2_REUSE     (1u << 5) /* honours tx_meta.ref_pkt */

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
	uint16_t reserved;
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

#define GMTP_HAL_TX_F_NONLOCAL_SRC (1u << 0) /* keep src (relay rewrite) */
#define GMTP_HAL_TX_F_CSUM_PARTIAL (1u << 1) /* let offload finish csum */
#define GMTP_HAL_TX_F_MCAST        (1u << 2)

struct gmtp_hal_tx_meta {
	struct gmtp_hal_addr src;   /* AF_UNSPEC: chosen by the route */
	struct gmtp_hal_addr dst;
	uint16_t encap_sport;       /* UDP only */
	uint16_t encap_dport;
	uint8_t ttl;                /* 0: port default */
	uint8_t dir;                /* enum gmtp_hal_tx_dir */
	uint16_t reserved;
	uint32_t ifindex;           /* 0: chosen by the route */
	uint32_t flags;             /* GMTP_HAL_TX_F_* */
	const gmtp_hal_pkt_t *ref_pkt; /* for dir != ROUTE, else NULL */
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
	GMTP_HAL_CONSUMED = 2  /* NF_STOLEN, PFIL_CONSUMED, WFP absorb;
				* the core now owns pkt */
};

/* [atomic] On-path hook. pkt's data starts at the GMTP header. */
typedef enum gmtp_hal_verdict (*gmtp_hal_hook_fn)(
	void *arg, enum gmtp_hal_hook_point point, gmtp_hal_pkt_t *pkt,
	const struct gmtp_hal_rx_meta *meta);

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
	int (*mcast_leave)(void *tp, const struct gmtp_hal_addr *group,
			   uint32_t ifindex);
	/* [sleepable] On-path hooks; NULL if no TP_CAP_ONPATH_HOOKS. */
	int (*hook_register)(void *tp, uint32_t point_mask,
			     gmtp_hal_hook_fn fn, void *arg);
	void (*hook_unregister)(void *tp, gmtp_hal_hook_fn fn, void *arg);
};

/* ------------------------------------------------------------------ */
/* 15. Socket upcalls (core -> OS socket layer)                        */
/* ------------------------------------------------------------------ */
/*
 * One table per OS socket flavour, one sk cookie per connection. The
 * connection state lives in the core; the OS object (struct sock, WSK
 * socket, libgmtp handle, Zephyr net_context) wraps it.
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

	int (*enter)(void *sk);             /* 0 or GMTP_EBUSY */
	void (*exit)(void *sk);
	/* Queue payload for the application; consumes pkt. Data starts at
	 * the payload. GMTP_ENOBUFS when the receive buffer is full. */
	int (*deliver)(void *sk, gmtp_hal_pkt_t *pkt);
	void (*readable)(void *sk);         /* sk_data_ready */
	void (*writable)(void *sk);         /* gmtp_write_space */
	void (*state_change)(void *sk, int new_state);
	void (*error)(void *sk, int err);   /* enum gmtp_err */
};

#ifdef __cplusplus
}
#endif

#endif /* GMTP_HAL_H */
