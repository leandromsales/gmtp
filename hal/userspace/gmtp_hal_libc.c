/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Thread-safe user-space HAL for libgmtp / relayd / GStreamer (#138).
 * Uses libc, pthreads (POSIX) and CRITICAL_SECTION (Windows).
 */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
# define _POSIX_C_SOURCE 200809L
#endif
#include "gmtp_hal.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
# include <windows.h>
# include <stdlib.h>
#else
# include <pthread.h>
# include <errno.h>
# if defined(__linux__)
#  include <sys/random.h>
# endif
# include <time.h>
#endif

#define LIBC_LOCK_MAGIC 0x4C4F434Bu /* 'LOCK' */

struct libc_lock {
	uint32_t magic;
#ifdef _WIN32
	CRITICAL_SECTION cs;
	int inited;
#else
	pthread_mutex_t mu;
	int inited;
#endif
};

uint32_t gmtp_hal_version(void)
{
	return GMTP_HAL_VERSION;
}

uint32_t gmtp_hal_caps(void)
{
	return GMTP_HAL_CAP_THREADS | GMTP_HAL_CAP_SLEEPABLE |
	       GMTP_HAL_CAP_HW_RNG_SEED;
}

void *gmtp_hal_alloc(size_t size, unsigned int flags)
{
	void *p;

	if (flags & GMTP_HAL_ALLOC_ZERO)
		p = calloc(1, size ? size : 1);
	else
		p = malloc(size ? size : 1);
	return p;
}

void gmtp_hal_free(void *ptr)
{
	free(ptr);
}

int gmtp_hal_lock_init(gmtp_hal_lock_t *lock)
{
	struct libc_lock *l;

	if (!lock)
		return GMTP_EINVAL;
	gmtp_hal_memset(lock, 0, sizeof(*lock));
	l = (struct libc_lock *)(void *)lock->opaque;
	GMTP_HAL_STATIC_ASSERT(sizeof(*l) <= sizeof(lock->opaque),
			       "libc lock fits HAL lock storage");
#ifdef _WIN32
	InitializeCriticalSection(&l->cs);
#else
	if (pthread_mutex_init(&l->mu, 0) != 0)
		return GMTP_ENOMEM;
#endif
	l->inited = 1;
	l->magic = LIBC_LOCK_MAGIC;
	return GMTP_OK;
}

void gmtp_hal_lock_destroy(gmtp_hal_lock_t *lock)
{
	struct libc_lock *l;

	if (!lock)
		return;
	l = (struct libc_lock *)(void *)lock->opaque;
	if (l->magic != LIBC_LOCK_MAGIC || !l->inited)
		return;
#ifdef _WIN32
	DeleteCriticalSection(&l->cs);
#else
	pthread_mutex_destroy(&l->mu);
#endif
	l->inited = 0;
	l->magic = 0;
}

void gmtp_hal_lock(gmtp_hal_lock_t *lock)
{
	struct libc_lock *l = (struct libc_lock *)(void *)lock->opaque;

	if (l->magic != LIBC_LOCK_MAGIC)
		return;
#ifdef _WIN32
	EnterCriticalSection(&l->cs);
#else
	pthread_mutex_lock(&l->mu);
#endif
}

void gmtp_hal_unlock(gmtp_hal_lock_t *lock)
{
	struct libc_lock *l = (struct libc_lock *)(void *)lock->opaque;

	if (l->magic != LIBC_LOCK_MAGIC)
		return;
#ifdef _WIN32
	LeaveCriticalSection(&l->cs);
#else
	pthread_mutex_unlock(&l->mu);
#endif
}

uint64_t gmtp_hal_div64_u64(uint64_t a, uint64_t b)
{
	return b ? a / b : 0;
}

void gmtp_hal_random_bytes(void *buf, size_t len)
{
	uint8_t *p = buf;

	if (!p || !len)
		return;
#ifdef _WIN32
	while (len) {
		unsigned int r;

		if (rand_s(&r) != 0)
			r = (unsigned int)rand();
		*p++ = (uint8_t)r;
		len--;
		if (len) {
			*p++ = (uint8_t)(r >> 8);
			len--;
		}
		if (len) {
			*p++ = (uint8_t)(r >> 16);
			len--;
		}
		if (len) {
			*p++ = (uint8_t)(r >> 24);
			len--;
		}
	}
#elif defined(__APPLE__) || defined(__FreeBSD__)
	arc4random_buf(p, len);
#elif defined(__linux__)
	while (len) {
		ssize_t n = getrandom(p, len, 0);

		if (n < 0) {
			if (errno == EINTR)
				continue;
			/* Last-resort non-crypto fallback. */
			*p++ = (uint8_t)rand();
			len--;
			continue;
		}
		p += (size_t)n;
		len -= (size_t)n;
	}
#else
	while (len--)
		*p++ = (uint8_t)rand();
#endif
}

uint64_t gmtp_hal_now_ns(void)
{
#ifdef _WIN32
	static LARGE_INTEGER freq;
	LARGE_INTEGER t;

	if (freq.QuadPart == 0)
		QueryPerformanceFrequency(&freq);
	QueryPerformanceCounter(&t);
	if (freq.QuadPart == 0)
		return 0;
	return (uint64_t)t.QuadPart * 1000000000ull / (uint64_t)freq.QuadPart;
#else
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}

uint32_t gmtp_hal_now_ms32(void)
{
	return (uint32_t)(gmtp_hal_now_ns() / 1000000ull);
}

#include <stdio.h>

void gmtp_hal_assert_fail(const char *expr, const char *file, int line)
{
	fprintf(stderr, "gmtp_hal_assert_fail: %s at %s:%d\n",
		expr ? expr : "?", file ? file : "?", line);
	abort();
}
