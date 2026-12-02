// SPDX-License-Identifier: GPL-2.0-only
#include "gmtp_hal.h"

extern int gmtp_r9_missing;
int helper_not_prefixed(void);
int gmtp_r9_ok(void);

int helper_not_prefixed(void)
{
	return (int)gmtp_hal_caps();
}

int gmtp_r9_ok(void)
{
	return helper_not_prefixed() + gmtp_r9_missing;
}
