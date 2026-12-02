/* SPDX-License-Identifier: GPL-2.0-only */
#include "gmtp_test.h"
#include "gmtp_hal_mock.h"
#include "gmtp/core.h"

GMTP_TEST(test_sizes)
{
	struct gmtp_core_sizes s;

	gmtp_core_object_sizes(&s);
	GMTP_CHECK(s.core >= sizeof(struct gmtp_core_cfg));
	GMTP_CHECK(s.conn == (uint32_t)sizeof(struct gmtp_fsm_conn));
	GMTP_CHECK(s.flow == (uint32_t)sizeof(struct gmtp_flow_entry));
	GMTP_CHECK(s.client == (uint32_t)sizeof(struct gmtp_client_entry));
	GMTP_CHECK(s.mcc == (uint32_t)sizeof(struct gmtp_mcc));
	GMTP_CHECK(s.wire_pkt == (uint32_t)sizeof(struct gmtp_wire_pkt));
}

GMTP_TEST(test_create_destroy)
{
	struct gmtp_core *c = 0;
	struct gmtp_core_cfg cfg = { 4, 8 };

	gmtp_mock_reset();
	GMTP_CHECK_EQ_U(gmtp_core_create(&cfg, &c), GMTP_OK);
	GMTP_CHECK(c != 0);
	GMTP_CHECK_EQ_U(c->cfg.max_flows, 4);
	GMTP_CHECK_EQ_U(c->hal_version, GMTP_HAL_VERSION);
	GMTP_CHECK(gmtp_relay_flow_add(&c->relays, (const uint8_t *)"abcdefghijklmnop", 0, 6) != 0);
	gmtp_core_destroy(c);
	GMTP_CHECK_EQ_U(gmtp_mock_live_allocs(), 0);
	GMTP_CHECK_EQ_U(gmtp_mock_violations(), 0);
}

GMTP_TEST(test_create_rejects_bad_out)
{
	gmtp_mock_reset();
	GMTP_CHECK_EQ_U(gmtp_core_create(0, 0), GMTP_EINVAL);
}

int main(void)
{
	GMTP_RUN(test_sizes);
	GMTP_RUN(test_create_destroy);
	GMTP_RUN(test_create_rejects_bad_out);
	return GMTP_TEST_SUMMARY();
}
