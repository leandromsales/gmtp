/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/* Internal portable socket backend (POSIX or Winsock2). */
#ifndef RELAYD_OS_NET_H
#define RELAYD_OS_NET_H

#include "gmtp/addr.h"

#include <stddef.h>
#include <stdint.h>

typedef struct relayd_sock relayd_sock;

int relayd_net_init(void);
void relayd_net_shutdown(void);

int relayd_udp_open(relayd_sock **out, uint8_t family);
int relayd_udp_bind(relayd_sock *s, const struct gmtp_hal_addr *addr,
		    uint16_t port);
int relayd_udp_local(relayd_sock *s, struct gmtp_hal_addr *addr,
		     uint16_t *port);
int relayd_udp_sendto(relayd_sock *s, const void *buf, size_t len,
		      const struct gmtp_hal_addr *addr, uint16_t port);
int relayd_udp_recvfrom(relayd_sock *s, void *buf, size_t cap, size_t *out_len,
			struct gmtp_hal_addr *addr, uint16_t *port);
int relayd_udp_join_mcast(relayd_sock *s, const struct gmtp_hal_addr *group,
			  const char *iface);
int relayd_sock_set_nonblock(relayd_sock *s, int nonblock);

int relayd_tcp_listen(relayd_sock **out, const struct gmtp_hal_addr *addr,
		      uint16_t port);
int relayd_tcp_accept(relayd_sock *ls, relayd_sock **out,
		      struct gmtp_hal_addr *addr, uint16_t *port);
int relayd_tcp_recv(relayd_sock *s, void *buf, size_t cap, size_t *out_len);
int relayd_tcp_sendall(relayd_sock *s, const void *buf, size_t len);

void relayd_sock_close(relayd_sock *s);
intptr_t relayd_sock_handle(const relayd_sock *s);
int relayd_sock_local(relayd_sock *s, struct gmtp_hal_addr *addr,
		      uint16_t *port);

int relayd_resolve(const char *host, uint16_t port, uint8_t family_pref,
		   struct gmtp_hal_addr *addr, uint16_t *out_port);
int relayd_poll_handles(const intptr_t *handles, unsigned n, int *readable,
			int timeout_ms);
int relayd_addr_to_string(const struct gmtp_hal_addr *addr, char *out,
			  size_t cap);

typedef struct relayd_mutex relayd_mutex;
int relayd_mutex_init(relayd_mutex **out);
void relayd_mutex_lock(relayd_mutex *m);
void relayd_mutex_unlock(relayd_mutex *m);
void relayd_mutex_destroy(relayd_mutex *m);

/*
 * Stop / event flags. MSVC (and clang-cl targeting it) do not enable
 * <stdatomic.h> unless /experimental:c11atomics is passed, so Windows
 * uses Interlocked* while POSIX uses C11 atomics.
 */
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
typedef volatile long relayd_flag;
static inline void relayd_flag_init(relayd_flag *f)
{
	*f = 0;
}
static inline void relayd_flag_set(relayd_flag *f, int v)
{
	InterlockedExchange(f, (long)v);
}
static inline int relayd_flag_get(relayd_flag *f)
{
	return (int)InterlockedCompareExchange(f, 0, 0);
}
#else
#include <stdatomic.h>
typedef atomic_int relayd_flag;
static inline void relayd_flag_init(relayd_flag *f)
{
	atomic_init(f, 0);
}
static inline void relayd_flag_set(relayd_flag *f, int v)
{
	atomic_store(f, v);
}
static inline int relayd_flag_get(const relayd_flag *f)
{
	return atomic_load(f);
}
#endif

#endif
