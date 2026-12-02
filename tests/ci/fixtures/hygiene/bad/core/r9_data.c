/* SPDX-License-Identifier: GPL-2.0-only */
/* R9-data: one static and one global mutable object. */
static int gmtp_fx_counter;
int gmtp_fx_total = 5;

int gmtp_fx_bump(void)
{
	return ++gmtp_fx_counter + gmtp_fx_total;
}
