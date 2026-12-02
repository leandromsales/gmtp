// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * net.gmtp.cc_default and net.gmtp.cc_allowed (issue #138, Section 7.1.4).
 */
#include <linux/sysctl.h>
#include <linux/capability.h>
#include <linux/uaccess.h>
#include <linux/string.h>

#include "gmtp.h"

int sysctl_gmtp_cc_default __read_mostly;
char sysctl_gmtp_cc_allowed[64] __read_mostly = "0 1 2 3 4";

static struct ctl_table_header *gmtp_sysctl_hdr;

static int gmtp_proc_cc_default(const struct ctl_table *table, int write,
				void *buffer, size_t *lenp, loff_t *ppos)
{
	int min = 0, max = 0xFE;
	struct ctl_table tmp = *table;

	if (write && !capable(CAP_NET_ADMIN))
		return -EPERM;
	tmp.extra1 = &min;
	tmp.extra2 = &max;
	return proc_dointvec_minmax(&tmp, write, buffer, lenp, ppos);
}

static int gmtp_proc_cc_allowed(const struct ctl_table *table, int write,
				void *buffer, size_t *lenp, loff_t *ppos)
{
	if (write && !capable(CAP_NET_ADMIN))
		return -EPERM;
	return proc_dostring(table, write, buffer, lenp, ppos);
}

static struct ctl_table gmtp_table[] = {
	{
		.procname	= "cc_default",
		.data		= &sysctl_gmtp_cc_default,
		.maxlen		= sizeof(int),
		.mode		= 0644,
		.proc_handler	= gmtp_proc_cc_default,
	},
	{
		.procname	= "cc_allowed",
		.data		= sysctl_gmtp_cc_allowed,
		.maxlen		= sizeof(sysctl_gmtp_cc_allowed),
		.mode		= 0644,
		.proc_handler	= gmtp_proc_cc_allowed,
	},
};

int gmtp_sysctl_register(void)
{
	gmtp_sysctl_hdr = register_net_sysctl(&init_net, "net/gmtp", gmtp_table);
	return gmtp_sysctl_hdr ? 0 : -ENOMEM;
}

void gmtp_sysctl_unregister(void)
{
	if (gmtp_sysctl_hdr) {
		unregister_net_sysctl_table(gmtp_sysctl_hdr);
		gmtp_sysctl_hdr = NULL;
	}
}
