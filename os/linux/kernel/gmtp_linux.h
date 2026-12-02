/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gmtp_linux.h - Linux kernel HAL adapter public helpers (issue #71).
 *
 * Glue only: the portable protocol lives in core/. These declarations
 * are for net/gmtp (gmtp/common and the host/ns3 forks) to consume the
 * shared core and to keep NF_REPEAT out of nf_hook_slow().
 */
#ifndef GMTP_LINUX_H
#define GMTP_LINUX_H

#include "gmtp_hal.h"

#ifdef __KERNEL__
#include <linux/skbuff.h>
#include <linux/netfilter.h>
#include <linux/netfilter_ipv4.h>
#endif

/* Map the Linux/TCP-numbered socket state onto the portable FSM
 * (core/include/gmtp/fsm.h). Returned / accepted values are
 * enum gmtp_fsm_state, kept as int so this header can be included
 * alongside include/linux/gmtp.h (which already defines GMTP_ROLE_*).
 * The parameter is not called sk_state: that name is a kernel macro.
 */
int gmtp_linux_state_to_fsm(int kernel_state);
int gmtp_linux_state_from_fsm(int fsm_state);

#ifdef __KERNEL__
/*
 * Run a netfilter hook callback, looping GMTP_HAL_REPEAT / NF_REPEAT
 * inside the adapter (limit GMTP_HAL_REPEAT_MAX, H6). Never returns
 * NF_REPEAT to nf_hook_slow(), which has no such case on mainline.
 */
unsigned int gmtp_linux_nf_run(unsigned int (*fn)(void *priv,
						  struct sk_buff *skb,
						  const struct nf_hook_state *state),
			       void *priv, struct sk_buff *skb,
			       const struct nf_hook_state *state);

/* Apply a HAL hook_out rewrite to an IPv4 sk_buff (PASS_REWRITTEN / REPEAT). */
int gmtp_linux_apply_hook_out(struct sk_buff *skb,
			      const struct gmtp_hal_hook_out *out);

/* Fill hook_meta from an IPv4 sk_buff at the given hook point. */
void gmtp_linux_fill_hook_meta(struct sk_buff *skb,
			       enum gmtp_hal_hook_point point,
			       struct gmtp_hal_hook_meta *meta);

/* Map a HAL verdict to a netfilter verdict (REPEAT is not representable). */
unsigned int gmtp_linux_nf_verdict(enum gmtp_hal_verdict v,
				   struct sk_buff *skb);
#endif /* __KERNEL__ */

#endif /* GMTP_LINUX_H */
