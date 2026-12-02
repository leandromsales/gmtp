/* SPDX-License-Identifier: GPL-2.0-only */
#include <string.h>
#include "gmtp_test.h"
#include "gmtp/fsm.h"

GMTP_TEST(test_client_happy_path)
{
	struct gmtp_fsm_conn c;
	struct gmtp_wire_pkt p;

	gmtp_fsm_init(&c, GMTP_ROLE_CLIENT);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_CLOSED);
	GMTP_CHECK(gmtp_fsm_legal(&c, GMTP_EV_CONNECT));
	GMTP_CHECK(!gmtp_fsm_legal(&c, GMTP_EV_LISTEN));
	GMTP_CHECK_EQ_U(gmtp_fsm_apply(&c, GMTP_EV_CONNECT, 0), GMTP_OK);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_REQUESTING);
	GMTP_CHECK_EQ_U(c.gss, 1);

	memset(&p, 0, sizeof(p));
	p.hdr.type = GMTP_WIRE_REQUESTNOTIFY;
	p.hdr.seq = 7;
	p.v.reqnotify.rn_code = GMTP_RN_OK;
	p.hdr.flowname[0] = 0xab;
	GMTP_CHECK_EQ_U(gmtp_fsm_apply(&c, GMTP_EV_PKT_REQUESTNOTIFY, &p), GMTP_OK);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_OPEN);
	GMTP_CHECK_EQ_U(c.gsr, 7);
	GMTP_CHECK(c.has_flowname);
	GMTP_CHECK_EQ_U(c.flowname[0], 0xab);

	GMTP_CHECK_EQ_U(gmtp_fsm_apply(&c, GMTP_EV_PKT_DATA, &p), GMTP_OK);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_OPEN);
	GMTP_CHECK_EQ_U(gmtp_fsm_apply(&c, GMTP_EV_CLOSE, 0), GMTP_OK);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_ACTIVE_CLOSEREQ);
	GMTP_CHECK_EQ_U(gmtp_fsm_apply(&c, GMTP_EV_PKT_CLOSE, 0), GMTP_OK);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_TIME_WAIT);
	GMTP_CHECK_EQ_U(gmtp_fsm_apply(&c, GMTP_EV_TIMEOUT, 0), GMTP_OK);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_CLOSED);
}

GMTP_TEST(test_client_refused)
{
	struct gmtp_fsm_conn c;
	struct gmtp_wire_pkt p;

	gmtp_fsm_init(&c, GMTP_ROLE_CLIENT);
	gmtp_fsm_apply(&c, GMTP_EV_CONNECT, 0);
	memset(&p, 0, sizeof(p));
	p.v.reqnotify.rn_code = 1;
	GMTP_CHECK_EQ_U(gmtp_fsm_apply(&c, GMTP_EV_PKT_REQUESTNOTIFY, &p), GMTP_OK);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_CLOSED);
}

GMTP_TEST(test_server_path)
{
	struct gmtp_fsm_conn c;

	gmtp_fsm_init(&c, GMTP_ROLE_SERVER);
	GMTP_CHECK_EQ_U(gmtp_fsm_apply(&c, GMTP_EV_LISTEN, 0), GMTP_OK);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_LISTEN);
	GMTP_CHECK_EQ_U(gmtp_fsm_apply(&c, GMTP_EV_PKT_REQUEST, 0), GMTP_OK);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_REQUEST_RECV);
	GMTP_CHECK_EQ_U(gmtp_fsm_apply(&c, GMTP_EV_ACCEPT, 0), GMTP_OK);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_OPEN);
	GMTP_CHECK_EQ_U(gmtp_fsm_apply(&c, GMTP_EV_PKT_CLOSE, 0), GMTP_OK);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_PASSIVE_CLOSE);
	GMTP_CHECK_EQ_U(gmtp_fsm_apply(&c, GMTP_EV_CLOSE, 0), GMTP_OK);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_CLOSING);
	GMTP_CHECK_EQ_U(gmtp_fsm_apply(&c, GMTP_EV_TIMEOUT, 0), GMTP_OK);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_TIME_WAIT);
	GMTP_CHECK_EQ_U(gmtp_fsm_apply(&c, GMTP_EV_TIMEOUT, 0), GMTP_OK);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_CLOSED);
}

GMTP_TEST(test_relay_delegate)
{
	struct gmtp_fsm_conn c;

	gmtp_fsm_init(&c, GMTP_ROLE_RELAY);
	gmtp_fsm_apply(&c, GMTP_EV_LISTEN, 0);
	gmtp_fsm_apply(&c, GMTP_EV_PKT_REQUEST, 0);
	gmtp_fsm_apply(&c, GMTP_EV_ACCEPT, 0);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_OPEN);
	GMTP_CHECK_EQ_U(gmtp_fsm_apply(&c, GMTP_EV_PKT_DELEGATE, 0), GMTP_OK);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_DELEGATED);
	GMTP_CHECK_EQ_U(gmtp_fsm_apply(&c, GMTP_EV_PKT_DELEGATE_REPLY, 0), GMTP_OK);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_OPEN);
}

GMTP_TEST(test_illegal_and_names)
{
	struct gmtp_fsm_conn c;

	gmtp_fsm_init(&c, GMTP_ROLE_CLIENT);
	GMTP_CHECK_EQ_U(gmtp_fsm_apply(&c, GMTP_EV_LISTEN, 0), GMTP_EPROTO);
	GMTP_CHECK_EQ_U(c.state, GMTP_ST_CLOSED);
	GMTP_CHECK_EQ_U(gmtp_fsm_apply(&c, GMTP_EV_MAX, 0), GMTP_EINVAL);
	GMTP_CHECK(gmtp_fsm_event_from_type(GMTP_WIRE_DATA) == GMTP_EV_PKT_DATA);
	GMTP_CHECK(gmtp_fsm_event_from_type(99) == GMTP_EV_MAX);
	GMTP_CHECK(gmtp_fsm_state_name(GMTP_ST_OPEN)[0] == 'O');
	GMTP_CHECK(gmtp_fsm_role_name(GMTP_ROLE_RELAY)[0] == 'r');
}

int main(void)
{
	GMTP_RUN(test_client_happy_path);
	GMTP_RUN(test_client_refused);
	GMTP_RUN(test_server_path);
	GMTP_RUN(test_relay_delegate);
	GMTP_RUN(test_illegal_and_names);
	return GMTP_TEST_SUMMARY();
}
