/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Minimal stand-in for <linux/types.h> so that the real GMTP uapi header
 * (linux/patches/host-linux-net-next-latest/include/uapi/linux/gmtp.h)
 * can be compiled in user space on any OS. The __beNN types are plain
 * integers here, exactly as they are for the kernel compiler (sparse
 * annotations only); byte order is whatever the code assigns.
 */
#ifndef GMTP_VECTORS_SHIM_LINUX_TYPES_H
#define GMTP_VECTORS_SHIM_LINUX_TYPES_H
#include <stdint.h>
typedef uint8_t  __u8;
typedef uint16_t __u16;
typedef uint32_t __u32;
typedef uint64_t __u64;
#define __aligned_u64 __u64 __attribute__((aligned(8)))
typedef uint16_t __be16;
typedef uint32_t __be32;
#endif
