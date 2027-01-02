/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * fsm.c - GMTP connection state machine for client, server and relay roles.
 */
#include "gmtp/fsm.h"

static const char *const gmtp_fsm_state_names[] = {
	"CLOSED", "LISTEN", "REQUESTING", "REQUEST_RECV", "OPEN",
	"ACTIVE_CLOSEREQ", "PASSIVE_CLOSE", "CLOSING", "TIME_WAIT", "DELEGATED"
};

static const char *const gmtp_fsm_role_names[] = {
	"undefined", "listen", "client", "reporter", "server", "relay",
	"client-relay"
};

const char *gmtp_fsm_state_name(enum gmtp_fsm_state st)
{
	if ((unsigned int)st >= GMTP_ST_MAX)
		return "invalid";
	return gmtp_fsm_state_names[st];
}

const char *gmtp_fsm_role_name(enum gmtp_fsm_role role)
{
	if ((unsigned int)role > GMTP_ROLE_CLIENT_RELAY)
		return "invalid";
	return gmtp_fsm_role_names[role];
}

void gmtp_fsm_init(struct gmtp_fsm_conn *c, enum gmtp_fsm_role role)
{
	gmtp_hal_memset(c, 0, sizeof(*c));
	c->state = GMTP_ST_CLOSED;
	c->role = role;
}

enum gmtp_fsm_event gmtp_fsm_event_from_type(unsigned int type)
{
	switch (type) {
	case GMTP_WIRE_REQUEST:         return GMTP_EV_PKT_REQUEST;
	case GMTP_WIRE_REQUESTNOTIFY:   return GMTP_EV_PKT_REQUESTNOTIFY;
	case GMTP_WIRE_REGISTER:        return GMTP_EV_PKT_REGISTER;
	case GMTP_WIRE_REGISTER_REPLY:  return GMTP_EV_PKT_REGISTER_REPLY;
	case GMTP_WIRE_ROUTE_NOTIFY:    return GMTP_EV_PKT_ROUTE_NOTIFY;
	case GMTP_WIRE_DATA:
	case GMTP_WIRE_DATAACK:         return GMTP_EV_PKT_DATA;
	case GMTP_WIRE_ACK:             return GMTP_EV_PKT_ACK;
	case GMTP_WIRE_FEEDBACK:        return GMTP_EV_PKT_FEEDBACK;
	case GMTP_WIRE_ELECT_REQUEST:   return GMTP_EV_PKT_ELECT_REQUEST;
	case GMTP_WIRE_ELECT_RESPONSE:  return GMTP_EV_PKT_ELECT_RESPONSE;
	case GMTP_WIRE_CLOSE:           return GMTP_EV_PKT_CLOSE;
	case GMTP_WIRE_RESET:           return GMTP_EV_PKT_RESET;
	case GMTP_WIRE_DELEGATE:        return GMTP_EV_PKT_DELEGATE;
	case GMTP_WIRE_DELEGATE_REPLY:  return GMTP_EV_PKT_DELEGATE_REPLY;
	default:                        return GMTP_EV_MAX;
	}
}

static int is_client_like(enum gmtp_fsm_role role)
{
	return role == GMTP_ROLE_CLIENT || role == GMTP_ROLE_REPORTER ||
	       role == GMTP_ROLE_CLIENT_RELAY;
}

static int is_server_like(enum gmtp_fsm_role role)
{
	return role == GMTP_ROLE_SERVER || role == GMTP_ROLE_LISTEN ||
	       role == GMTP_ROLE_RELAY;
}

static int data_event(enum gmtp_fsm_event ev)
{
	return ev == GMTP_EV_PKT_DATA || ev == GMTP_EV_PKT_ACK ||
	       ev == GMTP_EV_PKT_FEEDBACK || ev == GMTP_EV_PKT_ELECT_REQUEST ||
	       ev == GMTP_EV_PKT_ELECT_RESPONSE || ev == GMTP_EV_PKT_REGISTER ||
	       ev == GMTP_EV_PKT_REGISTER_REPLY || ev == GMTP_EV_PKT_ROUTE_NOTIFY;
}

static enum gmtp_fsm_state next_state(const struct gmtp_fsm_conn *c,
				      enum gmtp_fsm_event ev,
				      const struct gmtp_wire_pkt *pkt,
				      int *ok)
{
	enum gmtp_fsm_state st = c->state;

	*ok = 1;
	switch (st) {
	case GMTP_ST_CLOSED:
		if (ev == GMTP_EV_LISTEN && is_server_like(c->role))
			return GMTP_ST_LISTEN;
		if (ev == GMTP_EV_CONNECT && is_client_like(c->role))
			return GMTP_ST_REQUESTING;
		break;
	case GMTP_ST_LISTEN:
		if (ev == GMTP_EV_PKT_REQUEST)
			return GMTP_ST_REQUEST_RECV;
		if (ev == GMTP_EV_CLOSE)
			return GMTP_ST_CLOSED;
		if (ev == GMTP_EV_PKT_RESET)
			return GMTP_ST_LISTEN;
		break;
	case GMTP_ST_REQUESTING:
		if (ev == GMTP_EV_PKT_REQUESTNOTIFY) {
			if (pkt && pkt->v.reqnotify.rn_code != GMTP_RN_OK)
				return GMTP_ST_CLOSED;
			return GMTP_ST_OPEN;
		}
		if (ev == GMTP_EV_PKT_REGISTER_REPLY ||
		    ev == GMTP_EV_PKT_ROUTE_NOTIFY)
			return GMTP_ST_OPEN;
		if (ev == GMTP_EV_PKT_RESET || ev == GMTP_EV_TIMEOUT ||
		    ev == GMTP_EV_CLOSE)
			return GMTP_ST_CLOSED;
		break;
	case GMTP_ST_REQUEST_RECV:
		if (ev == GMTP_EV_ACCEPT)
			return GMTP_ST_OPEN;
		if (ev == GMTP_EV_PKT_REGISTER && c->role == GMTP_ROLE_RELAY)
			return GMTP_ST_REQUEST_RECV;
		if (ev == GMTP_EV_PKT_RESET || ev == GMTP_EV_PKT_CLOSE ||
		    ev == GMTP_EV_TIMEOUT || ev == GMTP_EV_CLOSE)
			return GMTP_ST_CLOSED;
		break;
	case GMTP_ST_OPEN:
		if (data_event(ev))
			return GMTP_ST_OPEN;
		if (ev == GMTP_EV_CLOSE)
			return GMTP_ST_ACTIVE_CLOSEREQ;
		if (ev == GMTP_EV_PKT_CLOSE)
			return GMTP_ST_PASSIVE_CLOSE;
		if (ev == GMTP_EV_PKT_RESET)
			return GMTP_ST_CLOSED;
		if (ev == GMTP_EV_DELEGATE || ev == GMTP_EV_PKT_DELEGATE)
			return c->role == GMTP_ROLE_RELAY ? GMTP_ST_DELEGATED
							 : GMTP_ST_OPEN;
		if (ev == GMTP_EV_PKT_REQUESTNOTIFY)
			return GMTP_ST_OPEN;
		break;
	case GMTP_ST_ACTIVE_CLOSEREQ:
		if (ev == GMTP_EV_PKT_CLOSE || ev == GMTP_EV_PKT_RESET ||
		    ev == GMTP_EV_TIMEOUT)
			return ev == GMTP_EV_PKT_RESET ? GMTP_ST_CLOSED
						       : GMTP_ST_TIME_WAIT;
		if (data_event(ev))
			return GMTP_ST_ACTIVE_CLOSEREQ;
		break;
	case GMTP_ST_PASSIVE_CLOSE:
		if (ev == GMTP_EV_CLOSE)
			return GMTP_ST_CLOSING;
		if (ev == GMTP_EV_PKT_RESET || ev == GMTP_EV_TIMEOUT)
			return GMTP_ST_CLOSED;
		if (ev == GMTP_EV_PKT_CLOSE)
			return GMTP_ST_PASSIVE_CLOSE;
		break;
	case GMTP_ST_CLOSING:
		if (ev == GMTP_EV_PKT_RESET)
			return GMTP_ST_CLOSED;
		if (ev == GMTP_EV_TIMEOUT || ev == GMTP_EV_PKT_CLOSE)
			return GMTP_ST_TIME_WAIT;
		break;
	case GMTP_ST_TIME_WAIT:
		if (ev == GMTP_EV_TIMEOUT)
			return GMTP_ST_CLOSED;
		if (ev == GMTP_EV_PKT_RESET || ev == GMTP_EV_PKT_CLOSE)
			return GMTP_ST_TIME_WAIT;
		break;
	case GMTP_ST_DELEGATED:
		if (ev == GMTP_EV_PKT_DELEGATE_REPLY)
			return GMTP_ST_OPEN;
		if (ev == GMTP_EV_PKT_RESET || ev == GMTP_EV_CLOSE)
			return GMTP_ST_CLOSED;
		if (ev == GMTP_EV_PKT_CLOSE)
			return GMTP_ST_PASSIVE_CLOSE;
		if (data_event(ev) || ev == GMTP_EV_PKT_DELEGATE)
			return GMTP_ST_DELEGATED;
		break;
	default:
		break;
	}
	*ok = 0;
	return st;
}

int gmtp_fsm_legal(const struct gmtp_fsm_conn *c, enum gmtp_fsm_event ev)
{
	int ok;
	enum gmtp_fsm_state st;

	if (!c || ev >= GMTP_EV_MAX)
		return 0;
	st = next_state(c, ev, 0, &ok);
	(void)st;
	return ok;
}

int gmtp_fsm_apply(struct gmtp_fsm_conn *c, enum gmtp_fsm_event ev,
		   const struct gmtp_wire_pkt *pkt)
{
	int ok;
	enum gmtp_fsm_state st;

	if (!c || ev >= GMTP_EV_MAX)
		return GMTP_EINVAL;
	st = next_state(c, ev, pkt, &ok);
	if (!ok)
		return GMTP_EPROTO;
	if (ev == GMTP_EV_CONNECT) {
		c->iss = c->iss ? c->iss : 1;
		c->gss = c->iss;
	}
	if (pkt) {
		c->gsr = pkt->hdr.seq;
		if (!c->has_flowname) {
			gmtp_hal_memcpy(c->flowname, pkt->hdr.flowname,
					GMTP_WIRE_FLOWNAME_LEN);
			c->has_flowname = 1;
		}
	}
	c->state = st;
	return GMTP_OK;
}
