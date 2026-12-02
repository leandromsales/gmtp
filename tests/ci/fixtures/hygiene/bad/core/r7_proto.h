/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef GMTP_R7_PROTO_H
#define GMTP_R7_PROTO_H
#define IPPROTO_GMTP (254)
enum { GMTP_PROTO_COMPAT = 0xfe };
static inline int gmtp_r7_is(int ip_proto) { return ip_proto == 100; }
#endif /* GMTP_R7_PROTO_H */
