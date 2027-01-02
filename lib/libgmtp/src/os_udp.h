/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/* Internal UDP socket backend contract (POSIX or Winsock). */
#ifndef GMTP_OS_UDP_H
#define GMTP_OS_UDP_H

#include "gmtp/addr.h"

#include <stddef.h>
#include <stdint.h>

typedef struct gmtp_os_udp gmtp_os_udp;

int gmtp_os_global_init(void);
void gmtp_os_global_shutdown(void);

int gmtp_os_udp_open(gmtp_os_udp **out, uint8_t family);
void gmtp_os_udp_close(gmtp_os_udp *u);

int gmtp_os_udp_bind(gmtp_os_udp *u, const struct gmtp_hal_addr *addr,
		     uint16_t port);
int gmtp_os_udp_local(gmtp_os_udp *u, struct gmtp_hal_addr *addr,
		      uint16_t *port);
int gmtp_os_udp_sendto(gmtp_os_udp *u, const void *buf, size_t len,
		       const struct gmtp_hal_addr *addr, uint16_t port);
int gmtp_os_udp_recvfrom(gmtp_os_udp *u, void *buf, size_t cap, size_t *out_len,
			 struct gmtp_hal_addr *addr, uint16_t *port);
int gmtp_os_udp_join_mcast(gmtp_os_udp *u, const struct gmtp_hal_addr *group,
			   const char *iface);
int gmtp_os_udp_leave_mcast(gmtp_os_udp *u, const struct gmtp_hal_addr *group,
			    const char *iface);
int gmtp_os_udp_set_nonblock(gmtp_os_udp *u, int nonblock);
int gmtp_os_udp_set_reuse(gmtp_os_udp *u, int on);
int gmtp_os_udp_set_recv_timeout(gmtp_os_udp *u, int timeout_ms);
int gmtp_os_udp_wait_read(gmtp_os_udp *u, int timeout_ms);
intptr_t gmtp_os_udp_handle(gmtp_os_udp *u);

int gmtp_os_resolve(const char *host, uint16_t port, uint8_t family_pref,
		    struct gmtp_hal_addr *addr, uint16_t *out_port);
int gmtp_os_poll_handles(const intptr_t *handles, unsigned n,
			 int *readable, int timeout_ms);
int gmtp_os_addr_to_string(const struct gmtp_hal_addr *addr, char *out,
			   size_t cap);

#endif
