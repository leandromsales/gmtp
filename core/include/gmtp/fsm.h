/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * fsm.h - portable GMTP connection state machine (client, server, relay).
 *
 * States correspond to include/linux/gmtp.h but use core-local numeric
 * values, not Linux TCP state numbers (those are remapped by #71).
 */
#ifndef GMTP_FSM_H
#define GMTP_FSM_H

#include "gmtp_hal.h"
#include "gmtp/wire.h"

#ifdef __cplusplus
extern "C" {
#endif

enum gmtp_fsm_state {
	GMTP_ST_CLOSED = 0,
	GMTP_ST_LISTEN,
	GMTP_ST_REQUESTING,
	GMTP_ST_REQUEST_RECV,
	GMTP_ST_OPEN,
	GMTP_ST_ACTIVE_CLOSEREQ,
	GMTP_ST_PASSIVE_CLOSE,
	GMTP_ST_CLOSING,
	GMTP_ST_TIME_WAIT,
	GMTP_ST_DELEGATED,
	GMTP_ST_MAX
};

enum gmtp_fsm_role {
	GMTP_ROLE_UNDEFINED = 0,
	GMTP_ROLE_LISTEN,
	GMTP_ROLE_CLIENT,
	GMTP_ROLE_REPORTER,
	GMTP_ROLE_SERVER,
	GMTP_ROLE_RELAY,
	GMTP_ROLE_CLIENT_RELAY
};

enum gmtp_fsm_event {
	GMTP_EV_LISTEN = 0,
	GMTP_EV_CONNECT,
	GMTP_EV_ACCEPT,
	GMTP_EV_CLOSE,
	GMTP_EV_TIMEOUT,
	GMTP_EV_DELEGATE,
	GMTP_EV_PKT_REQUEST,
	GMTP_EV_PKT_REQUESTNOTIFY,
	GMTP_EV_PKT_REGISTER,
	GMTP_EV_PKT_REGISTER_REPLY,
	GMTP_EV_PKT_ROUTE_NOTIFY,
	GMTP_EV_PKT_DATA,
	GMTP_EV_PKT_ACK,
	GMTP_EV_PKT_FEEDBACK,
	GMTP_EV_PKT_ELECT_REQUEST,
	GMTP_EV_PKT_ELECT_RESPONSE,
	GMTP_EV_PKT_CLOSE,
	GMTP_EV_PKT_RESET,
	GMTP_EV_PKT_DELEGATE,
	GMTP_EV_PKT_DELEGATE_REPLY,
	GMTP_EV_MAX
};

/* rn_code of REQUESTNOTIFY: 0 accept, other values refuse. */
#define GMTP_RN_OK 0

struct gmtp_fsm_conn {
	enum gmtp_fsm_state state;
	enum gmtp_fsm_role role;
	uint32_t iss;
	uint32_t gss;
	uint32_t gsr;
	uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN];
	uint8_t has_flowname;
};

void gmtp_fsm_init(struct gmtp_fsm_conn *c, enum gmtp_fsm_role role);
int gmtp_fsm_legal(const struct gmtp_fsm_conn *c, enum gmtp_fsm_event ev);
int gmtp_fsm_apply(struct gmtp_fsm_conn *c, enum gmtp_fsm_event ev,
		   const struct gmtp_wire_pkt *pkt);
enum gmtp_fsm_event gmtp_fsm_event_from_type(unsigned int type);
const char *gmtp_fsm_state_name(enum gmtp_fsm_state st);
const char *gmtp_fsm_role_name(enum gmtp_fsm_role role);

#ifdef __cplusplus
}
#endif

#endif /* GMTP_FSM_H */
