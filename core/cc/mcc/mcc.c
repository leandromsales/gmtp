/* SPDX-License-Identifier: GPL-2.0-only */
#include "gmtp/cc.h"

void gmtp_mcc_init(struct gmtp_mcc *m, uint16_t mss, uint32_t rtt_us)
{
	gmtp_hal_memset(m, 0, sizeof(*m));
	m->kind = GMTP_MCC_SLOW_START;
	m->mss = mss ? mss : 1;
	m->rtt_us = rtt_us ? rtt_us : 1;
	m->p_ppm = 0;
	m->x_bps = gmtp_mcc_calc_x(m->mss, m->rtt_us, GMTP_MCC_SMALLEST_P_PPM);
}

uint32_t gmtp_mcc_update(struct gmtp_mcc *m, uint32_t rtt_us, uint32_t p_ppm)
{
	if (rtt_us)
		m->rtt_us = rtt_us;
	if (p_ppm)
		m->p_ppm = p_ppm;
	if (m->p_ppm == 0) {
		m->kind = GMTP_MCC_SLOW_START;
		m->x_bps = gmtp_mcc_calc_x(m->mss, m->rtt_us,
					   GMTP_MCC_SMALLEST_P_PPM);
	} else {
		m->kind = GMTP_MCC_CONGESTION_AVOIDANCE;
		m->x_bps = gmtp_mcc_calc_x(m->mss, m->rtt_us, m->p_ppm);
	}
	return m->x_bps;
}

uint32_t gmtp_mcc_on_no_loss(struct gmtp_mcc *m, uint32_t x_recv_bps)
{
	uint32_t cap;

	m->x_recv_bps = x_recv_bps;
	if (m->p_ppm != 0)
		return gmtp_mcc_update(m, 0, 0);
	m->kind = GMTP_MCC_SLOW_START;
	if (m->x_bps < ((uint32_t)~0u) / 2u)
		m->x_bps *= 2u;
	else
		m->x_bps = (uint32_t)~0u;
	cap = x_recv_bps > 0 ? x_recv_bps * 2u : m->x_bps;
	if (m->x_bps > cap)
		m->x_bps = cap;
	return m->x_bps;
}
