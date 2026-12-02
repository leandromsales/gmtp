// SPDX-License-Identifier: GPL-2.0-only
#include "transport/udp/framing.h"

struct gmtp_fx_state;
int gmtp_fx_step(struct gmtp_fx_state *s, int ev);

int gmtp_udp_frame(gmtp_hal_pkt_t *pkt)
{
	return gmtp_fx_step(NULL, (int)gmtp_hal_pkt_len(pkt));
}
