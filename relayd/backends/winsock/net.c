/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include "os_net.h"
#include "gmtp_hal.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct relayd_sock {
	SOCKET fd;
	uint8_t family;
	uint8_t dual;
	uint8_t tcp;
};

static INIT_ONCE g_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_lock;
static int g_wsa;
static int g_wsa_refs;

static BOOL CALLBACK relayd_lock_init(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
	(void)once;
	(void)param;
	(void)ctx;
	InitializeCriticalSection(&g_lock);
	return TRUE;
}

int relayd_net_init(void)
{
	WSADATA wsa;

	if (!InitOnceExecuteOnce(&g_lock_once, relayd_lock_init, 0, 0))
		return GMTP_EIO;
	EnterCriticalSection(&g_lock);
	if (!g_wsa) {
		if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
			LeaveCriticalSection(&g_lock);
			return GMTP_EIO;
		}
		g_wsa = 1;
	}
	g_wsa_refs++;
	LeaveCriticalSection(&g_lock);
	return GMTP_OK;
}

void relayd_net_shutdown(void)
{
	if (!InitOnceExecuteOnce(&g_lock_once, relayd_lock_init, 0, 0))
		return;
	EnterCriticalSection(&g_lock);
	if (g_wsa_refs > 0)
		g_wsa_refs--;
	if (g_wsa_refs == 0 && g_wsa) {
		WSACleanup();
		g_wsa = 0;
	}
	LeaveCriticalSection(&g_lock);
}

static int map_wsa(int e)
{
	if (e == WSAEWOULDBLOCK || e == WSAEINTR || e == WSAETIMEDOUT)
		return (e == WSAETIMEDOUT) ? GMTP_ETIMEDOUT : GMTP_EAGAIN;
	if (e == WSAEINVAL || e == WSAEAFNOSUPPORT)
		return GMTP_EINVAL;
	if (e == WSAENOBUFS)
		return GMTP_ENOMEM;
	if (e == WSAEMSGSIZE)
		return GMTP_EMSGSIZE;
	if (e == WSAEADDRNOTAVAIL || e == WSAEADDRINUSE)
		return GMTP_EADDRNOTAVAIL;
	if (e == WSAENETUNREACH || e == WSAEHOSTUNREACH)
		return GMTP_EHOSTUNREACH;
	if (e == WSAECONNREFUSED)
		return GMTP_ECONNREFUSED;
	return GMTP_EIO;
}

static void v4_as_mapped(const struct gmtp_hal_addr *v4,
			 struct gmtp_hal_addr *out)
{
	uint8_t ip[16];

	memset(ip, 0, sizeof(ip));
	ip[10] = 0xff;
	ip[11] = 0xff;
	memcpy(ip + 12, v4->bytes, 4);
	gmtp_addr_set_ipv6(out, ip, 0);
}

static int to_sockaddr(const struct relayd_sock *s,
		       const struct gmtp_hal_addr *addr, uint16_t port,
		       struct sockaddr_storage *ss, int *len)
{
	struct gmtp_hal_addr c, send;

	if (!addr)
		return GMTP_EINVAL;
	gmtp_addr_canonical(&c, addr);
	send = c;
	if (s && s->family == GMTP_HAL_AF_INET6 &&
	    c.family == GMTP_HAL_AF_INET4)
		v4_as_mapped(&c, &send);
	memset(ss, 0, sizeof(*ss));
	if (send.family == GMTP_HAL_AF_INET6) {
		struct sockaddr_in6 *sa = (struct sockaddr_in6 *)ss;

		sa->sin6_family = AF_INET6;
		sa->sin6_port = htons(port);
		sa->sin6_scope_id = send.scope_id;
		memcpy(&sa->sin6_addr, send.bytes, 16);
		*len = (int)sizeof(*sa);
		return GMTP_OK;
	}
	if (send.family == GMTP_HAL_AF_INET4) {
		struct sockaddr_in *sa = (struct sockaddr_in *)ss;

		sa->sin_family = AF_INET;
		sa->sin_port = htons(port);
		memcpy(&sa->sin_addr, send.bytes, 4);
		*len = (int)sizeof(*sa);
		return GMTP_OK;
	}
	return GMTP_EINVAL;
}

static void from_sockaddr(const struct sockaddr *sa, struct gmtp_hal_addr *addr,
			  uint16_t *port)
{
	if (sa->sa_family == AF_INET6) {
		const struct sockaddr_in6 *s = (const struct sockaddr_in6 *)sa;

		gmtp_addr_set_ipv6(addr, (const uint8_t *)&s->sin6_addr,
				   s->sin6_scope_id);
		gmtp_addr_unmap_v4mapped(addr);
		if (port)
			*port = ntohs(s->sin6_port);
	} else if (sa->sa_family == AF_INET) {
		const struct sockaddr_in *s = (const struct sockaddr_in *)sa;

		gmtp_addr_set_ipv4(addr, (const uint8_t *)&s->sin_addr);
		if (port)
			*port = ntohs(s->sin_port);
	} else {
		gmtp_addr_clear(addr);
		if (port)
			*port = 0;
	}
}

static int open_udp(struct relayd_sock *s, uint8_t family)
{
	SOCKET fd;
	int one = 1, zero = 0;

	if (family == GMTP_HAL_AF_INET6) {
		fd = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
		if (fd == INVALID_SOCKET)
			return map_wsa(WSAGetLastError());
		(void)setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY,
				 (const char *)&zero, sizeof(zero));
		s->dual = 1;
	} else {
		fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (fd == INVALID_SOCKET)
			return map_wsa(WSAGetLastError());
		s->dual = 0;
	}
	(void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&one,
			 sizeof(one));
	s->fd = fd;
	s->family = family;
	s->tcp = 0;
	return GMTP_OK;
}

int relayd_udp_open(relayd_sock **out, uint8_t family)
{
	relayd_sock *s;
	int rc;

	if (!out)
		return GMTP_EINVAL;
	*out = 0;
	s = (relayd_sock *)calloc(1, sizeof(*s));
	if (!s)
		return GMTP_ENOMEM;
	s->fd = INVALID_SOCKET;
	if (family == GMTP_HAL_AF_INET4)
		rc = open_udp(s, GMTP_HAL_AF_INET4);
	else {
		rc = open_udp(s, GMTP_HAL_AF_INET6);
		if (rc != GMTP_OK && family != GMTP_HAL_AF_INET6)
			rc = open_udp(s, GMTP_HAL_AF_INET4);
	}
	if (rc != GMTP_OK) {
		free(s);
		return rc;
	}
	*out = s;
	return GMTP_OK;
}

static int bind_any(relayd_sock *s, const struct gmtp_hal_addr *addr,
		    uint16_t port)
{
	struct sockaddr_storage ss;
	int len;
	struct gmtp_hal_addr any;
	const struct gmtp_hal_addr *use = addr;
	int rc;

	if (!s)
		return GMTP_EINVAL;
	if (!use || use->family == GMTP_HAL_AF_UNSPEC) {
		gmtp_addr_clear(&any);
		if (s->family == GMTP_HAL_AF_INET6)
			gmtp_addr_set_ipv6(&any, (const uint8_t *)
					   "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0",
					   0);
		else
			gmtp_addr_set_ipv4_octets(&any, 0, 0, 0, 0);
		use = &any;
	}
	rc = to_sockaddr(s, use, port, &ss, &len);
	if (rc != GMTP_OK)
		return rc;
	if (bind(s->fd, (struct sockaddr *)&ss, len) != 0)
		return map_wsa(WSAGetLastError());
	return GMTP_OK;
}

int relayd_udp_bind(relayd_sock *s, const struct gmtp_hal_addr *addr,
		    uint16_t port)
{
	return bind_any(s, addr, port);
}

int relayd_sock_local(relayd_sock *s, struct gmtp_hal_addr *addr,
		      uint16_t *port)
{
	struct sockaddr_storage ss;
	int len = (int)sizeof(ss);

	if (!s || !addr || !port)
		return GMTP_EINVAL;
	if (getsockname(s->fd, (struct sockaddr *)&ss, &len) != 0)
		return map_wsa(WSAGetLastError());
	from_sockaddr((struct sockaddr *)&ss, addr, port);
	return GMTP_OK;
}

int relayd_udp_local(relayd_sock *s, struct gmtp_hal_addr *addr, uint16_t *port)
{
	return relayd_sock_local(s, addr, port);
}

int relayd_udp_sendto(relayd_sock *s, const void *buf, size_t len,
		      const struct gmtp_hal_addr *addr, uint16_t port)
{
	struct sockaddr_storage ss;
	int slen, n, rc;

	if (!s || !buf)
		return GMTP_EINVAL;
	rc = to_sockaddr(s, addr, port, &ss, &slen);
	if (rc != GMTP_OK)
		return rc;
	n = sendto(s->fd, (const char *)buf, (int)len, 0,
		   (struct sockaddr *)&ss, slen);
	if (n < 0)
		return map_wsa(WSAGetLastError());
	return n;
}

int relayd_udp_recvfrom(relayd_sock *s, void *buf, size_t cap, size_t *out_len,
			struct gmtp_hal_addr *addr, uint16_t *port)
{
	struct sockaddr_storage ss;
	int slen = (int)sizeof(ss);
	int n;

	if (!s || !buf || !out_len)
		return GMTP_EINVAL;
	n = recvfrom(s->fd, (char *)buf, (int)cap, 0, (struct sockaddr *)&ss,
		     &slen);
	if (n < 0)
		return map_wsa(WSAGetLastError());
	*out_len = (size_t)n;
	if (addr || port)
		from_sockaddr((struct sockaddr *)&ss, addr, port);
	return GMTP_OK;
}

int relayd_udp_join_mcast(relayd_sock *s, const struct gmtp_hal_addr *group,
			  const char *iface)
{
	struct gmtp_hal_addr c;

	(void)iface;
	if (!s || !group)
		return GMTP_EINVAL;
	gmtp_addr_canonical(&c, group);
	if (c.family == GMTP_HAL_AF_INET4) {
		struct ip_mreq m;

		memset(&m, 0, sizeof(m));
		memcpy(&m.imr_multiaddr, c.bytes, 4);
		if (setsockopt(s->fd, IPPROTO_IP, IP_ADD_MEMBERSHIP,
			       (const char *)&m, sizeof(m)) != 0)
			return map_wsa(WSAGetLastError());
		return GMTP_OK;
	}
	if (c.family == GMTP_HAL_AF_INET6) {
		struct ipv6_mreq m;

		memset(&m, 0, sizeof(m));
		memcpy(&m.ipv6mr_multiaddr, c.bytes, 16);
		if (setsockopt(s->fd, IPPROTO_IPV6, IPV6_ADD_MEMBERSHIP,
			       (const char *)&m, sizeof(m)) != 0)
			return map_wsa(WSAGetLastError());
		return GMTP_OK;
	}
	return GMTP_EINVAL;
}

int relayd_sock_set_nonblock(relayd_sock *s, int nonblock)
{
	u_long mode;

	if (!s)
		return GMTP_EINVAL;
	mode = nonblock ? 1ul : 0ul;
	if (ioctlsocket(s->fd, FIONBIO, &mode) != 0)
		return map_wsa(WSAGetLastError());
	return GMTP_OK;
}

int relayd_tcp_listen(relayd_sock **out, const struct gmtp_hal_addr *addr,
		      uint16_t port)
{
	relayd_sock *s;
	int rc, one = 1, zero = 0;
	SOCKET fd;
	uint8_t family = (addr && addr->family == GMTP_HAL_AF_INET4)
				 ? GMTP_HAL_AF_INET4
				 : GMTP_HAL_AF_INET6;

	if (!out)
		return GMTP_EINVAL;
	*out = 0;
	s = (relayd_sock *)calloc(1, sizeof(*s));
	if (!s)
		return GMTP_ENOMEM;
	s->fd = INVALID_SOCKET;
	s->tcp = 1;
	if (family == GMTP_HAL_AF_INET6) {
		fd = socket(AF_INET6, SOCK_STREAM, IPPROTO_TCP);
		if (fd == INVALID_SOCKET &&
		    (!addr || addr->family != GMTP_HAL_AF_INET6)) {
			fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
			family = GMTP_HAL_AF_INET4;
		} else if (fd != INVALID_SOCKET) {
			(void)setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY,
					 (const char *)&zero, sizeof(zero));
			s->dual = 1;
		}
	} else {
		fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	}
	if (fd == INVALID_SOCKET) {
		free(s);
		return map_wsa(WSAGetLastError());
	}
	(void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&one,
			 sizeof(one));
	s->fd = fd;
	s->family = family;
	rc = bind_any(s, addr, port);
	if (rc == GMTP_OK && listen(s->fd, 8) != 0)
		rc = map_wsa(WSAGetLastError());
	if (rc != GMTP_OK) {
		closesocket(fd);
		free(s);
		return rc;
	}
	(void)relayd_sock_set_nonblock(s, 1);
	*out = s;
	return GMTP_OK;
}

int relayd_tcp_accept(relayd_sock *ls, relayd_sock **out,
		      struct gmtp_hal_addr *addr, uint16_t *port)
{
	struct sockaddr_storage ss;
	int slen = (int)sizeof(ss);
	SOCKET fd;
	relayd_sock *c;

	if (!ls || !out)
		return GMTP_EINVAL;
	*out = 0;
	fd = accept(ls->fd, (struct sockaddr *)&ss, &slen);
	if (fd == INVALID_SOCKET)
		return map_wsa(WSAGetLastError());
	c = (relayd_sock *)calloc(1, sizeof(*c));
	if (!c) {
		closesocket(fd);
		return GMTP_ENOMEM;
	}
	c->fd = fd;
	c->tcp = 1;
	c->family = ls->family;
	c->dual = ls->dual;
	(void)relayd_sock_set_nonblock(c, 1);
	if (addr || port)
		from_sockaddr((struct sockaddr *)&ss, addr, port);
	*out = c;
	return GMTP_OK;
}

int relayd_tcp_recv(relayd_sock *s, void *buf, size_t cap, size_t *out_len)
{
	int n;

	if (!s || !buf || !out_len)
		return GMTP_EINVAL;
	n = recv(s->fd, (char *)buf, (int)cap, 0);
	if (n < 0)
		return map_wsa(WSAGetLastError());
	*out_len = (size_t)n;
	return GMTP_OK;
}

int relayd_tcp_sendall(relayd_sock *s, const void *buf, size_t len)
{
	const char *p = (const char *)buf;
	size_t off = 0;

	if (!s || (!buf && len))
		return GMTP_EINVAL;
	while (off < len) {
		int n = send(s->fd, p + off, (int)(len - off), 0);

		if (n < 0) {
			int e = WSAGetLastError();

			if (e == WSAEWOULDBLOCK || e == WSAEINTR)
				continue;
			return map_wsa(e);
		}
		if (n == 0)
			return GMTP_EIO;
		off += (size_t)n;
	}
	return GMTP_OK;
}

void relayd_sock_close(relayd_sock *s)
{
	if (!s)
		return;
	if (s->fd != INVALID_SOCKET)
		closesocket(s->fd);
	free(s);
}

intptr_t relayd_sock_handle(const relayd_sock *s)
{
	return s ? (intptr_t)s->fd : (intptr_t)INVALID_SOCKET;
}

int relayd_resolve(const char *host, uint16_t port, uint8_t family_pref,
		   struct gmtp_hal_addr *addr, uint16_t *out_port)
{
	struct addrinfo hints, *res = 0, *it;
	char portstr[16];
	int rc, af = AF_UNSPEC;

	if (!addr || !out_port)
		return GMTP_EINVAL;
	gmtp_addr_clear(addr);
	*out_port = port;
	if (!host || !host[0] || strcmp(host, "*") == 0) {
		if (family_pref == GMTP_HAL_AF_INET4)
			gmtp_addr_set_ipv4_octets(addr, 0, 0, 0, 0);
		else
			gmtp_addr_set_ipv6(addr, (const uint8_t *)
					   "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0",
					   0);
		return GMTP_OK;
	}
	if (family_pref == GMTP_HAL_AF_INET4)
		af = AF_INET;
	else if (family_pref == GMTP_HAL_AF_INET6)
		af = AF_INET6;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = af;
	hints.ai_socktype = SOCK_DGRAM;
	snprintf(portstr, sizeof(portstr), "%u", (unsigned)port);
	rc = getaddrinfo(host, portstr, &hints, &res);
	if (rc != 0 || !res)
		return GMTP_EADDRNOTAVAIL;
	for (it = res; it; it = it->ai_next) {
		if (it->ai_addr) {
			from_sockaddr(it->ai_addr, addr, out_port);
			freeaddrinfo(res);
			return GMTP_OK;
		}
	}
	freeaddrinfo(res);
	return GMTP_EADDRNOTAVAIL;
}

int relayd_poll_handles(const intptr_t *handles, unsigned n, int *readable,
			int timeout_ms)
{
	WSAPOLLFD pf[16];
	unsigned i;
	int rc;

	if (n > 16)
		return GMTP_EINVAL;
	for (i = 0; i < n; i++) {
		pf[i].fd = (SOCKET)handles[i];
		pf[i].events = POLLIN;
		pf[i].revents = 0;
		if (readable)
			readable[i] = 0;
	}
	rc = WSAPoll(pf, (ULONG)n, timeout_ms);
	if (rc < 0)
		return map_wsa(WSAGetLastError());
	if (rc == 0)
		return GMTP_EAGAIN;
	for (i = 0; i < n; i++) {
		if (readable && (pf[i].revents & (POLLIN | POLLHUP | POLLERR)))
			readable[i] = 1;
	}
	return GMTP_OK;
}

int relayd_addr_to_string(const struct gmtp_hal_addr *addr, char *out,
			  size_t cap)
{
	struct gmtp_hal_addr c;
	DWORD n;

	if (!addr || !out || cap < 8)
		return GMTP_EINVAL;
	gmtp_addr_canonical(&c, addr);
	if (c.family == GMTP_HAL_AF_INET4) {
		struct sockaddr_in sa;

		memset(&sa, 0, sizeof(sa));
		sa.sin_family = AF_INET;
		memcpy(&sa.sin_addr, c.bytes, 4);
		n = (DWORD)cap;
		if (WSAAddressToStringA((struct sockaddr *)&sa, sizeof(sa), 0,
					out, &n) != 0)
			return GMTP_EINVAL;
		return GMTP_OK;
	}
	if (c.family == GMTP_HAL_AF_INET6) {
		struct sockaddr_in6 sa;

		memset(&sa, 0, sizeof(sa));
		sa.sin6_family = AF_INET6;
		memcpy(&sa.sin6_addr, c.bytes, 16);
		n = (DWORD)cap;
		if (WSAAddressToStringA((struct sockaddr *)&sa, sizeof(sa), 0,
					out, &n) != 0)
			return GMTP_EINVAL;
		return GMTP_OK;
	}
	snprintf(out, cap, "unspec");
	return GMTP_OK;
}


struct relayd_mutex {
	CRITICAL_SECTION cs;
	int ready;
};

int relayd_mutex_init(relayd_mutex **out)
{
	relayd_mutex *m;

	if (!out)
		return GMTP_EINVAL;
	*out = 0;
	m = (relayd_mutex *)calloc(1, sizeof(*m));
	if (!m)
		return GMTP_ENOMEM;
	InitializeCriticalSection(&m->cs);
	m->ready = 1;
	*out = m;
	return GMTP_OK;
}

void relayd_mutex_lock(relayd_mutex *m)
{
	if (m && m->ready)
		EnterCriticalSection(&m->cs);
}

void relayd_mutex_unlock(relayd_mutex *m)
{
	if (m && m->ready)
		LeaveCriticalSection(&m->cs);
}

void relayd_mutex_destroy(relayd_mutex *m)
{
	if (!m)
		return;
	if (m->ready)
		DeleteCriticalSection(&m->cs);
	free(m);
}
