/* SPDX-License-Identifier: GPL-2.0-only */
/* R1-include-tree: transport/ may include core/include, hal/include and
 * itself, not the internals of core/. */
#include "core/src/internal.h"

int gmtp_fx_tree(void)
{
	return GMTP_FIXTURE_INTERNAL;
}
