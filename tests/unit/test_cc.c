/* SPDX-License-Identifier: GPL-2.0-only */
#include "gmtp_test.h"
#include "gmtp_hal_mock.h"
#include "gmtp/cc.h"

GMTP_TEST(test_mcc_equation_basic)
{
	uint32_t x, p;

	/* Non-zero RTT and a mid-range loss rate must produce a finite rate. */
	x = gmtp_mcc_calc_x(1000, 80000, 1000); /* 1000 B, 80 ms, p=0.1% */
	GMTP_CHECK(x > 0 && x < (uint32_t)~0u);
	/* Larger loss -> smaller rate. */
	GMTP_CHECK(gmtp_mcc_calc_x(1000, 80000, 10000) < x);
	/* RTT 0 returns the documented maximum. */
	GMTP_CHECK_EQ_U(gmtp_mcc_calc_x(1000, 0, 1000), (uint32_t)~0u);
	GMTP_CHECK_EQ_U(gmtp_mcc_invert_loss_event_rate(0), 1000000u);
	GMTP_CHECK_EQ_U(gmtp_mcc_invert_loss_event_rate((uint32_t)~0u), 0);
	p = gmtp_mcc_invert_loss_event_rate(10000);
	GMTP_CHECK(p >= 100);
	/* Reverse lookup is defined and in range. */
	p = gmtp_mcc_calc_x_reverse_lookup(37172);
	GMTP_CHECK(p > 0 && p <= 1000000u);
}

GMTP_TEST(test_mcc_state)
{
	struct gmtp_mcc m;
	uint32_t x0, x1;

	gmtp_mcc_init(&m, 1200, 50000);
	GMTP_CHECK_EQ_U(m.kind, GMTP_MCC_SLOW_START);
	x0 = m.x_bps;
	GMTP_CHECK(x0 > 0);
	x1 = gmtp_mcc_update(&m, 50000, 2000);
	GMTP_CHECK_EQ_U(m.kind, GMTP_MCC_CONGESTION_AVOIDANCE);
	GMTP_CHECK(x1 > 0);
	x1 = gmtp_mcc_on_no_loss(&m, 100000);
	GMTP_CHECK(x1 > 0);
}

GMTP_TEST(test_ucc_update)
{
	struct gmtp_ucc u;
	struct gmtp_ucc_input in;
	int32_t r;

	u.rate = 0;
	u.y = 0;
	in.r_prev = 40000;
	in.capacity = 100000;
	in.buffer_len = 0;
	in.rcv_bytes = 20000;
	in.elapsed_ms = 1000;
	in.worst_rtt = 64;
	in.h_user = 200;
	r = gmtp_ucc_update(&u, &in);
	GMTP_CHECK(r >= 1000);
	GMTP_CHECK(r <= 100000);
	GMTP_CHECK_EQ_U(u.rate, (uint32_t)r);
	/* Empty capacity is treated as 1, rate floors at 1000? capacity becomes 1 then clamp to C=1
	 * would be 1. Use a sane floor case: huge buffer should not crash. */
	in.buffer_len = 1000000;
	r = gmtp_ucc_update(&u, &in);
	GMTP_CHECK(r >= 1000);
}

int main(void)
{
	gmtp_mock_reset();
	GMTP_RUN(test_mcc_equation_basic);
	GMTP_RUN(test_mcc_state);
	GMTP_RUN(test_ucc_update);
	return GMTP_TEST_SUMMARY();
}
