/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef GMTP_LINUX_INTERNAL_H
#define GMTP_LINUX_INTERNAL_H

#include "gmtp_linux.h"

#ifdef __KERNEL__
#include <linux/skbuff.h>

gmtp_hal_pkt_t *gmtp_linux_pkt_wrap(struct sk_buff *skb, bool owned, bool borrowed);
struct sk_buff *gmtp_linux_pkt_skb(const gmtp_hal_pkt_t *pkt);
bool gmtp_linux_pkt_owned(const gmtp_hal_pkt_t *pkt);
void gmtp_linux_pkt_unwrap(gmtp_hal_pkt_t *pkt);
struct sk_buff *gmtp_linux_pkt_steal(gmtp_hal_pkt_t *pkt);
void gmtp_linux_hook_pkt_begin(gmtp_hal_pkt_t *pkt);
void gmtp_linux_hook_pkt_end(gmtp_hal_pkt_t *pkt);
#endif

#endif /* GMTP_LINUX_INTERNAL_H */
