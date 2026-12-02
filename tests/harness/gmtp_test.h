/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gmtp_test.h - minimal unit-test harness for the GMTP shared-core tests.
 *
 * Header only, C99, no allocation and no OS calls except the output hook,
 * so the same tests build on Linux, Windows (MSVC/ClangCL/MinGW), macOS,
 * FreeBSD and freestanding/RTOS images. Define GMTP_TEST_PUTS before
 * including this file to redirect output (for example to a UART); by
 * default it uses stdio.
 *
 *   GMTP_TEST(name) { GMTP_CHECK(expr); GMTP_CHECK_EQ_U(a, b); ... }
 *   int main(void) { GMTP_RUN(name); ...; return GMTP_TEST_SUMMARY(); }
 */
#ifndef GMTP_TEST_H
#define GMTP_TEST_H

#ifndef GMTP_TEST_PUTS
#include <stdio.h>
#define GMTP_TEST_PRINTF(...) printf(__VA_ARGS__)
#else
#define GMTP_TEST_PRINTF(...) GMTP_TEST_PUTS(__VA_ARGS__)
#endif

/* Exit code ctest reads as "skipped" (SKIP_RETURN_CODE). */
#define GMTP_TEST_SKIP_CODE 77

static int gmtp_test_failures;
static int gmtp_test_checks;
static int gmtp_test_cur_failed;
static int gmtp_test_ran;
static int gmtp_test_failed_tests;

#define GMTP_TEST(name) static void name(void)

#define GMTP_FAIL_AT(file, line, ...) do { \
	gmtp_test_failures++; gmtp_test_cur_failed = 1; \
	GMTP_TEST_PRINTF("  FAIL %s:%d: ", file, line); \
	GMTP_TEST_PRINTF(__VA_ARGS__); GMTP_TEST_PRINTF("\n"); \
} while (0)

#define GMTP_CHECK(expr) do { gmtp_test_checks++; \
	if (!(expr)) GMTP_FAIL_AT(__FILE__, __LINE__, "%s", #expr); } while (0)

#define GMTP_CHECK_EQ_U(a, b) do { \
	unsigned long long gmtp_a_ = (unsigned long long)(a); \
	unsigned long long gmtp_b_ = (unsigned long long)(b); \
	gmtp_test_checks++; \
	if (gmtp_a_ != gmtp_b_) GMTP_FAIL_AT(__FILE__, __LINE__, \
		"%s == %s (%llu != %llu)", #a, #b, gmtp_a_, gmtp_b_); \
} while (0)

#define GMTP_CHECK_MEM(a, b, n) do { \
	const unsigned char *gmtp_pa_ = (const unsigned char *)(a); \
	const unsigned char *gmtp_pb_ = (const unsigned char *)(b); \
	unsigned long gmtp_i_, gmtp_n_ = (unsigned long)(n); \
	gmtp_test_checks++; \
	for (gmtp_i_ = 0; gmtp_i_ < gmtp_n_; gmtp_i_++) \
		if (gmtp_pa_[gmtp_i_] != gmtp_pb_[gmtp_i_]) break; \
	if (gmtp_i_ != gmtp_n_) GMTP_FAIL_AT(__FILE__, __LINE__, \
		"%s and %s differ at byte %lu (%02x != %02x)", #a, #b, \
		gmtp_i_, gmtp_pa_[gmtp_i_], gmtp_pb_[gmtp_i_]); \
} while (0)

#define GMTP_RUN(name) do { \
	gmtp_test_cur_failed = 0; gmtp_test_ran++; name(); \
	if (gmtp_test_cur_failed) gmtp_test_failed_tests++; \
	GMTP_TEST_PRINTF("%s %s\n", gmtp_test_cur_failed ? "not ok" : "ok", #name); \
} while (0)

#define GMTP_TEST_SUMMARY() ( \
	GMTP_TEST_PRINTF("# %d tests, %d checks, %d failed checks, %d failed tests\n", \
		gmtp_test_ran, gmtp_test_checks, gmtp_test_failures, \
		gmtp_test_failed_tests), \
	gmtp_test_failures ? 1 : 0)

#endif /* GMTP_TEST_H */
