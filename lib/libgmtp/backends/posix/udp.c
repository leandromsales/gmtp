/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "os_udp.h"

#include "gmtp_hal.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef IPV6_ADD_MEMBERSHIP
#define IPV6_ADD_MEMBERSHIP IPV6_JOIN_GROUP
#endif
#ifndef IPV6_DROP_MEMBERSHIP
#define IPV6_DROP_MEMBERSHIP IPV6_LEAVE_GROUP
#endif

struct gmtp_os_udp {
	int fd;
	uint8_t family; /* 4 or 6 (6 may be dual-stack) */
	uint8_t dual;
};

int gmtp_os_global_init(void)
{
	return GMTP_OK;
}

void gmtp_os_global_shutdown(void)
{
}

static int map_errno(int e)
{
	if (e == EAGAIN || e == EWOULDBLOCK || e == EINTR)
		return GMTP_EAGAIN;
	if (e == EINVAL || e == EAFNOSUPPORT)
		return GMTP_EINVAL;
	if (e == ENOMEM || e == ENOBUFS)
		return GMTP_ENOMEM;
	if (e == EMSGSIZE)
		return GMTP_EMSGSIZE;
	if (e == EADDRNOTAVAIL || e == EADDRINUSE)
		return GMTP_EADDRNOTAVAIL;
	if (e == ENETUNREACH || e == EHOSTUNREACH)
		return GMTP_EHOSTUNREACH;
	if (e == ECONNREFUSED)
		return GMTP_ECONNREFUSED;
	if (e == ETIMEDOUT)
		return GMTP_ETIMEDOUT;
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
		       uint16_t port, struct sockaddr_storage *ss, socklen_t *len)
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
		*len = sizeof(*s);
		return GMTP_OK;
	}
	if (send.family == GMTP_HAL_AF_INET4) {
		struct sockaddr_in *s = (struct sockaddr_in *)ss;

		s->sin_family = AF_INET;
		s->sin_port = htons(port);
		memcpy(&s->sin_addr, send.bytes, 4);
		*len = sizeof(*s);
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
	int fd, one = 1, zero = 0;

	if (family == GMTP_HAL_AF_INET6) {
		fd = socket(AF_INET6, SOCK_DGRAM, IPPROTO_UDP);
		if (fd < 0)
			return map_errno(errno);
		(void)setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &zero, sizeof(zero));
		u->dual = 1;
	} else {
		fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (fd < 0)
			return map_errno(errno);
		u->dual = 0;
	}
	(void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_REUSEPORT
	(void)setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
#endif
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
	u = calloc(1, sizeof(*u));
	if (!u)
		return GMTP_ENOMEM;
	u->fd = -1;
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
	if (u->fd >= 0)
		close(u->fd);
	free(u);
}

int gmtp_os_udp_bind(gmtp_os_udp *u, const struct gmtp_hal_addr *addr,
		     uint16_t port)
{
	struct sockaddr_storage ss;
	socklen_t len;
	struct gmtp_hal_addr any;
	const struct gmtp_hal_addr *use = addr;
	int rc;

	if (!u)
		return GMTP_EINVAL;
	if (!use || use->family == GMTP_HAL_AF_UNSPEC) {
		gmtp_addr_clear(&any);
		if (u->family == GMTP_HAL_AF_INET6)
			gmtp_addr_set_ipv6(&any, (const uint8_t *)
					   "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 0);
		else
			gmtp_addr_set_ipv4_octets(&any, 0, 0, 0, 0);
		use = &any;
	}
	rc = to_sockaddr(u, use, port, &ss, &len);
	if (rc != GMTP_OK)
		return rc;
	if (bind(u->fd, (struct sockaddr *)&ss, len) != 0)
		return map_errno(errno);
	return GMTP_OK;
}

int gmtp_os_udp_local(gmtp_os_udp *u, struct gmtp_hal_addr *addr, uint16_t *port)
{
	struct sockaddr_storage ss;
	socklen_t len = sizeof(ss);

	if (!u || !addr)
		return GMTP_EINVAL;
	if (getsockname(u->fd, (struct sockaddr *)&ss, &len) != 0)
		return map_errno(errno);
	from_sockaddr((struct sockaddr *)&ss, addr, port);
	return GMTP_OK;
}

int gmtp_os_udp_sendto(gmtp_os_udp *u, const void *buf, size_t len,
		       const struct gmtp_hal_addr *addr, uint16_t port)
{
	struct sockaddr_storage ss;
	socklen_t slen;
	ssize_t n;
	int rc;

	if (!u || !buf)
		return GMTP_EINVAL;
	if (len > 0x7fffffff)
		return GMTP_EMSGSIZE;
	rc = to_sockaddr(u, addr, port, &ss, &slen);
	if (rc != GMTP_OK)
		return rc;
	n = sendto(u->fd, buf, len, 0, (struct sockaddr *)&ss, slen);
	if (n < 0)
		return map_errno(errno);
	return (int)n;
}

int gmtp_os_udp_recvfrom(gmtp_os_udp *u, void *buf, size_t cap, size_t *out_len,
			 struct gmtp_hal_addr *addr, uint16_t *port)
{
	struct sockaddr_storage ss;
	socklen_t slen = sizeof(ss);
	ssize_t n;

	if (!u || !buf)
		return GMTP_EINVAL;
	n = recvfrom(u->fd, buf, cap, 0, (struct sockaddr *)&ss, &slen);
	if (n < 0)
		return map_errno(errno);
	if (out_len)
		*out_len = (size_t)n;
	if (addr)
		from_sockaddr((struct sockaddr *)&ss, addr, port);
	return (int)n;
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
			       &m, sizeof(m)) != 0)
			return map_errno(errno);
		return GMTP_OK;
	}
	if (c.family == GMTP_HAL_AF_INET6) {
		struct ipv6_mreq m;

		memset(&m, 0, sizeof(m));
		memcpy(&m.ipv6mr_multiaddr, c.bytes, 16);
		m.ipv6mr_interface = 0;
		if (setsockopt(u->fd, IPPROTO_IPV6,
			       join ? IPV6_ADD_MEMBERSHIP : IPV6_DROP_MEMBERSHIP,
			       &m, sizeof(m)) != 0)
			return map_errno(errno);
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
	int flags;

	if (!u)
		return GMTP_EINVAL;
	flags = fcntl(u->fd, F_GETFL, 0);
	if (flags < 0)
		return map_errno(errno);
	if (nonblock)
		flags |= O_NONBLOCK;
	else
		flags &= ~O_NONBLOCK;
	if (fcntl(u->fd, F_SETFL, flags) < 0)
		return map_errno(errno);
	return GMTP_OK;
}

int gmtp_os_udp_set_reuse(gmtp_os_udp *u, int on)
{
	if (!u)
		return GMTP_EINVAL;
	if (setsockopt(u->fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) != 0)
		return map_errno(errno);
	return GMTP_OK;
}

int gmtp_os_udp_set_recv_timeout(gmtp_os_udp *u, int timeout_ms)
{
	struct timeval tv;

	if (!u)
		return GMTP_EINVAL;
	if (timeout_ms < 0)
		timeout_ms = 0;
	tv.tv_sec = timeout_ms / 1000;
	tv.tv_usec = (timeout_ms % 1000) * 1000;
	if (setsockopt(u->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != 0)
		return map_errno(errno);
	return GMTP_OK;
}

int gmtp_os_udp_wait_read(gmtp_os_udp *u, int timeout_ms)
{
	struct pollfd p;
	int n;

	if (!u)
		return GMTP_EINVAL;
	p.fd = u->fd;
	p.events = POLLIN;
	p.revents = 0;
	n = poll(&p, 1, timeout_ms);
	if (n < 0)
		return map_errno(errno);
	if (n == 0)
		return GMTP_ETIMEDOUT;
	return GMTP_OK;
}

intptr_t gmtp_os_udp_handle(gmtp_os_udp *u)
{
	return u ? (intptr_t)u->fd : -1;
}

int gmtp_os_resolve(const char *host, uint16_t port, uint8_t family_pref,
		    struct gmtp_hal_addr *addr, uint16_t *out_port)
{
	struct addrinfo hints, *res, *rp;
	char portstr[8];
	int err, af = AF_UNSPEC;

	if (!addr)
		return GMTP_EINVAL;
	gmtp_addr_clear(addr);
	if (out_port)
		*out_port = port;
	if (!host || !host[0] || strcmp(host, "*") == 0) {
		if (family_pref == GMTP_HAL_AF_INET4)
			gmtp_addr_set_ipv4_octets(addr, 0, 0, 0, 0);
		else
			gmtp_addr_set_ipv6(addr, (const uint8_t *)
					   "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 0);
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
		if (!inet_ntop(AF_INET6, c.bytes, out, (socklen_t)cap))
			return GMTP_EINVAL;
	} else if (c.family == GMTP_HAL_AF_INET4) {
		if (!inet_ntop(AF_INET, c.bytes, out, (socklen_t)cap))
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
	struct pollfd *p;
	unsigned i;
	int rc;

	if (!handles || !readable || n == 0)
		return GMTP_EINVAL;
	p = calloc(n, sizeof(*p));
	if (!p)
		return GMTP_ENOMEM;
	for (i = 0; i < n; i++) {
		p[i].fd = (int)handles[i];
		p[i].events = POLLIN;
		readable[i] = 0;
	}
	rc = poll(p, n, timeout_ms);
	if (rc < 0) {
		free(p);
		return map_errno(errno);
	}
	for (i = 0; i < n; i++)
		readable[i] = (p[i].revents & (POLLIN | POLLERR | POLLHUP)) ? 1 : 0;
	free(p);
	return rc == 0 ? GMTP_ETIMEDOUT : GMTP_OK;
}
