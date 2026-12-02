/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Userspace ABI for the Global Media Transmission Protocol.
 *
 * These numbers match the kernel uapi in include/uapi/linux/gmtp.h
 * (live trees): SOCK_GMTP 7, IPPROTO_GMTP 100, SOL_GMTP 300. Do not
 * invent a third socket-level value.
 *
 * IP protocol number: IANA assigned 100 to GMTP, and that is the default.
 * 254 (RFC 3692 experimental) is kept only for ns-3 and thesis
 * reproducibility, against a kernel built with
 * CONFIG_GMTP_IPPROTO_EXPERIMENTAL=y. Select it at build time with
 * -DGMTP_IPPROTO_COMPAT_254, or at run time with the environment variable
 * GMTP_IPPROTO=254 (read by gmtp_ipproto()). See docs/iana-protocol-100.md.
 */
#ifndef GMTP_USER_ABI_H
#define GMTP_USER_ABI_H

#ifndef SOCK_GMTP
#define SOCK_GMTP 7
#endif

#define GMTP_IPPROTO_IANA 100
#define GMTP_IPPROTO_EXPERIMENTAL 254

#ifndef IPPROTO_GMTP
#ifdef GMTP_IPPROTO_COMPAT_254
#define IPPROTO_GMTP GMTP_IPPROTO_EXPERIMENTAL
#else
#define IPPROTO_GMTP GMTP_IPPROTO_IANA
#endif
#endif

#ifndef SOL_GMTP
#define SOL_GMTP 300
#endif

#define GMTP_FLOWNAME_LEN 16
#define GMTP_MAX_RELAY_NUM 69

enum gmtp_sockopt_codes {
	GMTP_SOCKOPT_FLOWNAME = 1,
	GMTP_SOCKOPT_MEDIA_RATE = 2,
	GMTP_SOCKOPT_MAX_TX_RATE = 3,
	GMTP_SOCKOPT_UCC_TX_RATE = 4,
	GMTP_SOCKOPT_GET_CUR_MSS = 5,
	GMTP_SOCKOPT_SERVER_RTT = 6,
	GMTP_SOCKOPT_SERVER_TIMEWAIT = 7,
	GMTP_SOCKOPT_PULL = 8,
	GMTP_SOCKOPT_ROLE_RELAY = 9,
	GMTP_SOCKOPT_RELAY_ENABLED = 10,
	GMTP_SOCKOPT_NDP_RCV = 11,
	GMTP_SOCKOPT_NDP_SENT = 12,
	GMTP_SOCKOPT_UCC_TYPE = 13
};

#ifndef GMTP_NO_RUNTIME_HELPERS
#include <stdlib.h>
#include <string.h>

/*
 * IP protocol number to pass to socket(AF_INET, SOCK_GMTP, ...).
 * GMTP_IPPROTO=100 or GMTP_IPPROTO=254 in the environment overrides the
 * build-time IPPROTO_GMTP; any other value is ignored.
 */
static inline int gmtp_ipproto(void)
{
	const char *e = getenv("GMTP_IPPROTO");

	if (e && strcmp(e, "100") == 0)
		return GMTP_IPPROTO_IANA;
	if (e && strcmp(e, "254") == 0)
		return GMTP_IPPROTO_EXPERIMENTAL;
	return IPPROTO_GMTP;
}
#endif

#endif /* GMTP_USER_ABI_H */
