/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * proto.h - the single definition of the GMTP IP protocol numbers (ADR-0001
 * section 11 and hygiene rule R7). Every other portable file must use these
 * macros; it must not write 100 or 254 itself.
 *
 * IANA protocol 100 is the default. 254 remains available for ns-3 and
 * thesis reproducibility (#59).
 */
#ifndef GMTP_PROTO_H
#define GMTP_PROTO_H

#include "gmtp_hal.h"

#define GMTP_IPPROTO_IANA          100
#define GMTP_IPPROTO_EXPERIMENTAL  254
#define GMTP_IPPROTO_UDP            17  /* ORIGIN option: original transport was UDP */

/* The compiled-in default. A GMTP_HAL_TP_IP_RAW transport may still select 254.
 * Do not override a previously defined GMTP_IPPROTO (the Linux kernel uses
 * CONFIG_GMTP_IPPROTO, including the experimental 254 build). */
#ifndef GMTP_IPPROTO
#define GMTP_IPPROTO GMTP_IPPROTO_IANA
#endif

#endif /* GMTP_PROTO_H */
