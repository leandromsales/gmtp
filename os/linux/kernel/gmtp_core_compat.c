/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gmtp_core_compat.c - kernel-facing wrappers over the shared core (#71).
 *
 * MCC equation symbols keep the historical mcc_calc_x() names so
 * mcc_input.c / mcc_proto.h stay unchanged, but the implementation is
 * the single copy in core/cc/mcc/mcc_equation.c.
 *
 * State numbers used by struct sock->sk_state follow the Linux TCP
 * numbering in include/linux/gmtp.h; the portable FSM uses a compact
 * enum. These helpers are the remapping promised by core/include/gmtp/fsm.h.
 */
#include <linux/module.h>
#include <linux/types.h>

#include "gmtp/cc.h"
#include "gmtp/fsm.h"
#include "gmtp_linux.h"

u32 mcc_calc_x(u16 s, u32 R, u32 p);
u32 mcc_calc_x_reverse_lookup(u32 fvalue);
u32 mcc_invert_loss_event_rate(u32 loss_event_rate);

/* Historical kernel entry points, now forwarded to the shared core. */
u32 mcc_calc_x(u16 s, u32 R, u32 p)
{
	return gmtp_mcc_calc_x(s, R, p);
}
EXPORT_SYMBOL_GPL(mcc_calc_x);

u32 mcc_calc_x_reverse_lookup(u32 fvalue)
{
	return gmtp_mcc_calc_x_reverse_lookup(fvalue);
}
EXPORT_SYMBOL_GPL(mcc_calc_x_reverse_lookup);

u32 mcc_invert_loss_event_rate(u32 loss_event_rate)
{
	return gmtp_mcc_invert_loss_event_rate(loss_event_rate);
}
EXPORT_SYMBOL_GPL(mcc_invert_loss_event_rate);

int gmtp_linux_state_to_fsm(int kernel_state)
{
	/* Numbers are the Linux TCP-based GMTP states in include/linux/gmtp.h.
	 * Core values are enum gmtp_fsm_state in core/include/gmtp/fsm.h.
	 * This file must not include both headers: they both define GMTP_ROLE_*.
	 */
	switch (kernel_state) {
	case 1:  /* GMTP_OPEN = TCP_ESTABLISHED */
		return GMTP_ST_OPEN;
	case 2:  /* GMTP_REQUESTING = TCP_SYN_SENT */
		return GMTP_ST_REQUESTING;
	case 3:  /* GMTP_REQUEST_RECV = TCP_SYN_RECV */
	case 12: /* GMTP_NEW_SYN_RECV */
		return GMTP_ST_REQUEST_RECV;
	case 4:  /* GMTP_ACTIVE_CLOSEREQ = TCP_FIN_WAIT1 */
		return GMTP_ST_ACTIVE_CLOSEREQ;
	case 6:  /* GMTP_TIME_WAIT */
		return GMTP_ST_TIME_WAIT;
	case 7:  /* GMTP_CLOSED = TCP_CLOSE */
		return GMTP_ST_CLOSED;
	case 8:  /* GMTP_PASSIVE_CLOSE = TCP_CLOSE_WAIT */
		return GMTP_ST_PASSIVE_CLOSE;
	case 10: /* GMTP_LISTEN */
		return GMTP_ST_LISTEN;
	case 11: /* GMTP_CLOSING */
		return GMTP_ST_CLOSING;
	case 13: /* GMTP_DELEGATED */
		return GMTP_ST_DELEGATED;
	default:
		return GMTP_ST_CLOSED;
	}
}
EXPORT_SYMBOL_GPL(gmtp_linux_state_to_fsm);

int gmtp_linux_state_from_fsm(int fsm_state)
{
	switch (fsm_state) {
	case GMTP_ST_OPEN:
		return 1;
	case GMTP_ST_REQUESTING:
		return 2;
	case GMTP_ST_REQUEST_RECV:
		return 3;
	case GMTP_ST_ACTIVE_CLOSEREQ:
		return 4;
	case GMTP_ST_TIME_WAIT:
		return 6;
	case GMTP_ST_CLOSED:
		return 7;
	case GMTP_ST_PASSIVE_CLOSE:
		return 8;
	case GMTP_ST_LISTEN:
		return 10;
	case GMTP_ST_CLOSING:
		return 11;
	case GMTP_ST_DELEGATED:
		return 13;
	default:
		return 7;
	}
}
EXPORT_SYMBOL_GPL(gmtp_linux_state_from_fsm);
