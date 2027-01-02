/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#include "os_udp.h"
#include "gmtp_hal.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct gmtp_os_udp {
	SOCKET fd;
	uint8_t family;
	uint8_t dual;
};

static INIT_ONCE g_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_lock;
static int g_wsa;
static int g_wsa_refs;

static BOOL CALLBACK gmtp_lock_init(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
	(void)once;
	(void)param;
	(void)ctx;
	InitializeCriticalSection(&g_lock);
	return TRUE;
}

int gmtp_os_global_init(void)
{
	WSADATA wsa;

	if (!InitOnceExecuteOnce(&g_lock_once, gmtp_lock_init, 0, 0))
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

void gmtp_os_global_shutdown(void)
{
	if (!InitOnceExecuteOnce(&g_lock_once, gmtp_lock_init, 0, 0))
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

static void v4_as_mapped(const struct gmtp_hal_addr *v4, struct gmtp_hal_addr *out)
{
	uint8_t ip[16];

	memset(ip, 0, sizeof(ip));
	ip[10] = 0xff;
	ip[11] = 0xff;
	memcpy(ip + 12, v4->bytes, 4);
	gmtp_addr_set_ipv6(out, ip, 0);
}

static int to_sockaddr(const struct gmtp_os_udp *u, const struct gmtp_hal_addr *addr,
		       uint16_t port, struct sockaddr_storage *ss, int *len)
{
	struct gmtp_hal_addr c, send;

	if (!addr)
		return GMTP_EINVAL;
	gmtp_addr_canonical(&c, addr);
	send = c;
	if (u && u->family == GMTP_HAL_AF_INET6 && c.family == GMTP_HAL_AF_INET4)
		v4_as_mapped(&c, &send);
	memset(ss, 0, sizeof(*ss));
	if (send.family == GMTP_HAL_AF_INET6) {
		struct sockaddr_in6 *s = (struct sockaddr_in6 *)ss;

		s->sin6_family = AF_INET6;
		s->sin6_port = htons(port);
		s->sin6_scope_id = send.scope_id;
		memcpy(&s->sin6_addr, send.bytes, 16);
		*len = (int)sizeof(*s);
		return GMTP_OK;
	}
	if (send.family == GMTP_HAL_AF_INET4) {
		struct sockaddr_in *s = (struct sockaddr_in *)ss;

		s->sin_family = AF_INET;
		s->sin_port = htons(port);
		memcpy(&s->sin_addr, send.bytes, 4);
		*len = (int)sizeof(*s);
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

static int open_family(gmtp_os_udp *u, uint8_t family)
{
	SOCKET fd;
	int one = 1, zero = 0;

	if (family == GMTP_HAL_AF_INET6) {
		fd = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
		if (fd == INVALID_SOCKET)
			return map_wsa(WSAGetLastError());
		(void)setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY,
				 (const char *)&zero, sizeof(zero));
		u->dual = 1;
	} else {
		fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (fd == INVALID_SOCKET)
			return map_wsa(WSAGetLastError());
		u->dual = 0;
	}
	(void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&one,
			 sizeof(one));
	u->fd = fd;
	u->family = family;
	return GMTP_OK;
}

int gmtp_os_udp_open(gmtp_os_udp **out, uint8_t family)
{
	gmtp_os_udp *u;
	int rc;

	if (!out)
		return GMTP_EINVAL;
	*out = 0;
	rc = gmtp_os_global_init();
	if (rc != GMTP_OK)
		return rc;
	u = (gmtp_os_udp *)calloc(1, sizeof(*u));
	if (!u)
		return GMTP_ENOMEM;
	u->fd = INVALID_SOCKET;
	if (family == GMTP_HAL_AF_INET4)
		rc = open_family(u, GMTP_HAL_AF_INET4);
	else {
		rc = open_family(u, GMTP_HAL_AF_INET6);
		if (rc != GMTP_OK && family != GMTP_HAL_AF_INET6)
			rc = open_family(u, GMTP_HAL_AF_INET4);
	}
	if (rc != GMTP_OK) {
		free(u);
		return rc;
	}
	*out = u;
	return GMTP_OK;
}

void gmtp_os_udp_close(gmtp_os_udp *u)
{
	if (!u)
		return;
	if (u->fd != INVALID_SOCKET)
		closesocket(u->fd);
	free(u);
}

int gmtp_os_udp_bind(gmtp_os_udp *u, const struct gmtp_hal_addr *addr,
		     uint16_t port)
{
	struct sockaddr_storage ss;
	int len;
	struct gmtp_hal_addr any;
	const struct gmtp_hal_addr *use = addr;
	int rc;
	static const uint8_t z16[16] = {0};

	if (!u)
		return GMTP_EINVAL;
	if (!use || use->family == GMTP_HAL_AF_UNSPEC) {
		gmtp_addr_clear(&any);
		if (u->family == GMTP_HAL_AF_INET6)
			gmtp_addr_set_ipv6(&any, z16, 0);
		else
			gmtp_addr_set_ipv4_octets(&any, 0, 0, 0, 0);
		use = &any;
	}
	rc = to_sockaddr(u, use, port, &ss, &len);
	if (rc != GMTP_OK)
		return rc;
	if (bind(u->fd, (struct sockaddr *)&ss, len) != 0)
		return map_wsa(WSAGetLastError());
	return GMTP_OK;
}

int gmtp_os_udp_local(gmtp_os_udp *u, struct gmtp_hal_addr *addr, uint16_t *port)
{
	struct sockaddr_storage ss;
	int len = (int)sizeof(ss);

	if (!u || !addr)
		return GMTP_EINVAL;
	if (getsockname(u->fd, (struct sockaddr *)&ss, &len) != 0)
		return map_wsa(WSAGetLastError());
	from_sockaddr((struct sockaddr *)&ss, addr, port);
	return GMTP_OK;
}

int gmtp_os_udp_sendto(gmtp_os_udp *u, const void *buf, size_t len,
		       const struct gmtp_hal_addr *addr, uint16_t port)
{
	struct sockaddr_storage ss;
	int slen, n, rc;

	if (!u || !buf)
		return GMTP_EINVAL;
	if (len > 0x7fffffff)
		return GMTP_EMSGSIZE;
	rc = to_sockaddr(u, addr, port, &ss, &slen);
	if (rc != GMTP_OK)
		return rc;
	n = sendto(u->fd, (const char *)buf, (int)len, 0,
		   (struct sockaddr *)&ss, slen);
	if (n < 0)
		return map_wsa(WSAGetLastError());
	return n;
}

int gmtp_os_udp_recvfrom(gmtp_os_udp *u, void *buf, size_t cap, size_t *out_len,
			 struct gmtp_hal_addr *addr, uint16_t *port)
{
	struct sockaddr_storage ss;
	int slen = (int)sizeof(ss);
	int n;

	if (!u || !buf)
		return GMTP_EINVAL;
	n = recvfrom(u->fd, (char *)buf, (int)cap, 0, (struct sockaddr *)&ss, &slen);
	if (n < 0)
		return map_wsa(WSAGetLastError());
	if (out_len)
		*out_len = (size_t)n;
	if (addr)
		from_sockaddr((struct sockaddr *)&ss, addr, port);
	return n;
}

static int mcast_op(gmtp_os_udp *u, const struct gmtp_hal_addr *group,
		    const char *iface, int join)
{
	struct gmtp_hal_addr c;

	if (!u || !group)
		return GMTP_EINVAL;
	(void)iface;
	gmtp_addr_canonical(&c, group);
	if (c.family == GMTP_HAL_AF_INET4) {
		struct ip_mreq m;

		memset(&m, 0, sizeof(m));
		memcpy(&m.imr_multiaddr, c.bytes, 4);
		m.imr_interface.s_addr = htonl(INADDR_ANY);
		if (setsockopt(u->fd, IPPROTO_IP,
			       join ? IP_ADD_MEMBERSHIP : IP_DROP_MEMBERSHIP,
			       (const char *)&m, sizeof(m)) != 0)
			return map_wsa(WSAGetLastError());
		return GMTP_OK;
	}
	if (c.family == GMTP_HAL_AF_INET6) {
		struct ipv6_mreq m;

		memset(&m, 0, sizeof(m));
		memcpy(&m.ipv6mr_multiaddr, c.bytes, 16);
		m.ipv6mr_interface = 0;
		if (setsockopt(u->fd, IPPROTO_IPV6,
			       join ? IPV6_ADD_MEMBERSHIP : IPV6_DROP_MEMBERSHIP,
			       (const char *)&m, sizeof(m)) != 0)
			return map_wsa(WSAGetLastError());
		return GMTP_OK;
	}
	return GMTP_EINVAL;
}

int gmtp_os_udp_join_mcast(gmtp_os_udp *u, const struct gmtp_hal_addr *group,
			   const char *iface)
{
	return mcast_op(u, group, iface, 1);
}

int gmtp_os_udp_leave_mcast(gmtp_os_udp *u, const struct gmtp_hal_addr *group,
			    const char *iface)
{
	return mcast_op(u, group, iface, 0);
}

int gmtp_os_udp_set_nonblock(gmtp_os_udp *u, int nonblock)
{
	u_long mode;

	if (!u)
		return GMTP_EINVAL;
	mode = nonblock ? 1ul : 0ul;
	if (ioctlsocket(u->fd, FIONBIO, &mode) != 0)
		return map_wsa(WSAGetLastError());
	return GMTP_OK;
}

int gmtp_os_udp_set_reuse(gmtp_os_udp *u, int on)
{
	if (!u)
		return GMTP_EINVAL;
	if (setsockopt(u->fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&on,
		       sizeof(on)) != 0)
		return map_wsa(WSAGetLastError());
	return GMTP_OK;
}

int gmtp_os_udp_set_recv_timeout(gmtp_os_udp *u, int timeout_ms)
{
	DWORD tv;

	if (!u)
		return GMTP_EINVAL;
	if (timeout_ms < 0)
		timeout_ms = 0;
	tv = (DWORD)timeout_ms;
	if (setsockopt(u->fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv,
		       sizeof(tv)) != 0)
		return map_wsa(WSAGetLastError());
	return GMTP_OK;
}

int gmtp_os_udp_wait_read(gmtp_os_udp *u, int timeout_ms)
{
	WSAPOLLFD p;
	int n;

	if (!u)
		return GMTP_EINVAL;
	p.fd = u->fd;
	p.events = POLLIN;
	p.revents = 0;
	n = WSAPoll(&p, 1, timeout_ms);
	if (n < 0)
		return map_wsa(WSAGetLastError());
	if (n == 0)
		return GMTP_ETIMEDOUT;
	return GMTP_OK;
}

intptr_t gmtp_os_udp_handle(gmtp_os_udp *u)
{
	return u ? (intptr_t)u->fd : (intptr_t)INVALID_SOCKET;
}

int gmtp_os_resolve(const char *host, uint16_t port, uint8_t family_pref,
		    struct gmtp_hal_addr *addr, uint16_t *out_port)
{
	struct addrinfo hints, *res, *rp;
	char portstr[8];
	int err, af = AF_UNSPEC;
	static const uint8_t z16[16] = {0};

	if (!addr)
		return GMTP_EINVAL;
	if (gmtp_os_global_init() != GMTP_OK)
		return GMTP_EIO;
	gmtp_addr_clear(addr);
	if (out_port)
		*out_port = port;
	if (!host || !host[0] || strcmp(host, "*") == 0) {
		if (family_pref == GMTP_HAL_AF_INET4)
			gmtp_addr_set_ipv4_octets(addr, 0, 0, 0, 0);
		else
			gmtp_addr_set_ipv6(addr, z16, 0);
		return GMTP_OK;
	}
	if (family_pref == GMTP_HAL_AF_INET4)
		af = AF_INET;
	else if (family_pref == GMTP_HAL_AF_INET6)
		af = AF_INET6;
	memset(&hints, 0, sizeof(hints));
	hints.ai_socktype = SOCK_DGRAM;
	hints.ai_family = af;
	snprintf(portstr, sizeof(portstr), "%u", (unsigned)port);
	err = getaddrinfo(host, port ? portstr : 0, &hints, &res);
	if (err != 0)
		return GMTP_EHOSTUNREACH;
	for (rp = res; rp; rp = rp->ai_next) {
		if (rp->ai_family == AF_INET || rp->ai_family == AF_INET6) {
			from_sockaddr(rp->ai_addr, addr, out_port);
			if (port && out_port)
				*out_port = port;
			freeaddrinfo(res);
			return GMTP_OK;
		}
	}
	freeaddrinfo(res);
	return GMTP_EHOSTUNREACH;
}

int gmtp_os_addr_to_string(const struct gmtp_hal_addr *addr, char *out, size_t cap)
{
	struct gmtp_hal_addr c;

	if (!addr || !out || cap == 0)
		return GMTP_EINVAL;
	gmtp_addr_canonical(&c, addr);
	if (c.family == GMTP_HAL_AF_INET6) {
		if (!inet_ntop(AF_INET6, c.bytes, out, (DWORD)cap))
			return GMTP_EINVAL;
	} else if (c.family == GMTP_HAL_AF_INET4) {
		if (!inet_ntop(AF_INET, c.bytes, out, (DWORD)cap))
			return GMTP_EINVAL;
	} else {
		if (cap < 2)
			return GMTP_EINVAL;
		out[0] = '*';
		out[1] = 0;
	}
	return GMTP_OK;
}

int gmtp_os_poll_handles(const intptr_t *handles, unsigned n, int *readable,
			 int timeout_ms)
{
	WSAPOLLFD *p;
	unsigned i;
	int rc;

	if (!handles || !readable || n == 0)
		return GMTP_EINVAL;
	p = (WSAPOLLFD *)calloc(n, sizeof(*p));
	if (!p)
		return GMTP_ENOMEM;
	for (i = 0; i < n; i++) {
		p[i].fd = (SOCKET)handles[i];
		p[i].events = POLLIN;
		readable[i] = 0;
	}
	rc = WSAPoll(p, (ULONG)n, timeout_ms);
	if (rc < 0) {
		free(p);
		return map_wsa(WSAGetLastError());
	}
	for (i = 0; i < n; i++)
		readable[i] = (p[i].revents & (POLLIN | POLLERR | POLLHUP)) ? 1 : 0;
	free(p);
	return rc == 0 ? GMTP_ETIMEDOUT : GMTP_OK;
}
