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
	GMTP_SOCKOPT_UCC_TYPE = 13,
	GMTP_SOCKOPT_CCID = 14,
	GMTP_SOCKOPT_CCID_PREF_LIST = 15,
	GMTP_SOCKOPT_CC_PARAMS = 16,
	GMTP_SOCKOPT_CC_INFO = 17
};


#ifndef __aligned_u64
#if defined(_MSC_VER)
#define __aligned_u64 unsigned __int64
#else
#define __aligned_u64 uint64_t
#endif
#endif

#ifndef __u32
#include <stdint.h>
#define __u32 uint32_t
#define __u8  uint8_t
#endif

struct gmtp_cc_params_user {
	__u32 struct_size;
	__u32 flags;
	__u32 mask;
	__u32 fb_interval_ms;
	__u32 min_interval_us;
	__u32 s_nominal;
	__u32 header_h;
	__u32 t_mbi_s;
	__u32 cubic_c_q10;
	__u32 cubic_beta_q16;
	__u32 bbr_startup_gain_q16;
	__u32 bbr_loss_thresh_ppm;
	__u32 bbr_beta_q16;
	__u32 bbr_headroom_q16;
	__u32 nada_xref_us;
	__u32 nada_qth_us;
	__aligned_u64 rate_min;
	__aligned_u64 rate_max;
	__u8  ecn;
	__u8  ucc_mode;
	__u8  probe_rtt;
	__u8  reserved[5];
};

struct gmtp_cc_info {
	__u32 struct_size;
	__u8  ccid;
	__u8  ecn;
	__u8  state;
	__u8  flags;
	__aligned_u64 allowed_rate;
	__aligned_u64 pacing_rate;
	__aligned_u64 recv_rate;
	__u32 srtt_us;
	__u32 min_rtt_us;
	__u32 qdelay_us;
	__u32 loss_ppm;
	__u32 ce_ppm;
	__u32 n_feedback;
	__u32 n_nofeedback;
	__u32 n_cong_events;
	__u32 n_floor_excluded;
	__u8  limiting_reporter;
	__u8  reserved[3];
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
