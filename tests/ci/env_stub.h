/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * env_stub.h - minimal port environment for gmtp_hal.h (ADR-0001 6.1,
 * GMTP_HAL_ENV_HEADER). It uses only compiler-predefined macros and
 * builtins, so it works with -ffreestanding -nostdinc: CI compiles the
 * HAL header and every core/ and transport/ file against it to prove they
 * need nothing from a C library or an OS (tests/ci/check-core-hygiene.sh
 * rule R8, hal/Makefile header-check). GCC and Clang only.
 */
#ifndef GMTP_ENV_STUB_H
#define GMTP_ENV_STUB_H

typedef __UINT8_TYPE__ uint8_t;
typedef __UINT16_TYPE__ uint16_t;
typedef __UINT32_TYPE__ uint32_t;
typedef __UINT64_TYPE__ uint64_t;
typedef __INT32_TYPE__ int32_t;
typedef __INT64_TYPE__ int64_t;
typedef __SIZE_TYPE__ size_t;

#define bool _Bool
#define true 1
#define false 0
#define NULL ((void *)0)
#define UINT32_MAX (~(uint32_t)0)
#define UINT64_MAX (~(uint64_t)0)
#define INT64_MAX  ((int64_t)(UINT64_MAX >> 1))
#define INT64_MIN  (-INT64_MAX - 1)

#define gmtp_hal_memcpy(d, s, n)  __builtin_memcpy((d), (s), (n))
#define gmtp_hal_memmove(d, s, n) __builtin_memmove((d), (s), (n))
#define gmtp_hal_memset(d, c, n)  __builtin_memset((d), (c), (n))
#define gmtp_hal_memcmp(a, b, n)  __builtin_memcmp((a), (b), (n))

#endif /* GMTP_ENV_STUB_H */
