/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Linux raw-IP backend for the relayd kernel-to-UDP gateway (#65).
 * Compiled only on Linux (CMake). Opens SOCK_RAW sockets for IP
 * protocol 100 and, when configured, GMTP_IPPROTO_EXPERIMENTAL.
 */
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "gateway.h"

#include "gmtp/proto.h"
#include "gmtp_hal.h"

#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <arpa/inet.h>

struct raw_impl {
	int fd100;
	int fd254;
};

static int map_errno(int e)
{
	if (e == EAGAIN || e == EWOULDBLOCK || e == EINTR)
		return GMTP_EAGAIN;
	if (e == EACCES || e == EPERM)
		return GMTP_ENOTSUP;
	if (e == EINVAL)
		return GMTP_EINVAL;
	return GMTP_EIO;
}

static int open_raw(int proto)
{
	int fd, flags;

	fd = socket(AF_INET, SOCK_RAW, proto);
	if (fd < 0)
		return -1;
	flags = fcntl(fd, F_GETFL, 0);
	if (flags >= 0)
		(void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
	return fd;
}

int relayd_gateway_available(void)
{
	return 1;
}

int relayd_gateway_open(struct relayd_gateway *g, int want_iana,
			int want_experimental)
{
	struct raw_impl *impl;

	if (!g)
		return GMTP_EINVAL;
	memset(g, 0, sizeof(*g));
	g->want_iana = want_iana;
	g->want_experimental = want_experimental;
	if (!want_iana && !want_experimental)
		return GMTP_OK;
	impl = (struct raw_impl *)calloc(1, sizeof(*impl));
	if (!impl)
		return GMTP_ENOMEM;
	impl->fd100 = -1;
	impl->fd254 = -1;
	if (want_iana) {
		impl->fd100 = open_raw(GMTP_IPPROTO_IANA);
		if (impl->fd100 < 0) {
			free(impl);
			return map_errno(errno);
		}
		g->handles[g->nhandles++] = (intptr_t)impl->fd100;
	}
	if (want_experimental) {
		impl->fd254 = open_raw(GMTP_IPPROTO_EXPERIMENTAL);
		if (impl->fd254 < 0) {
			if (impl->fd100 >= 0)
				close(impl->fd100);
			free(impl);
			return map_errno(errno);
		}
		g->handles[g->nhandles++] = (intptr_t)impl->fd254;
	}
	g->impl = impl;
	g->ready = 1;
	return GMTP_OK;
}

void relayd_gateway_close(struct relayd_gateway *g)
{
	struct raw_impl *impl;

	if (!g || !g->impl)
		return;
	impl = (struct raw_impl *)g->impl;
	if (impl->fd100 >= 0)
		close(impl->fd100);
	if (impl->fd254 >= 0)
		close(impl->fd254);
	free(impl);
	g->impl = 0;
	g->ready = 0;
	g->nhandles = 0;
}

static int recv_one(int fd, uint8_t expect_proto, uint8_t *inner, size_t cap,
		    size_t *len, struct gmtp_hal_addr *src, uint8_t *proto)
{
	uint8_t buf[2048];
	struct sockaddr_in from;
	socklen_t flen = sizeof(from);
	ssize_t n;
	unsigned ihl;
	const struct iphdr *ip;

	n = recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &flen);
	if (n < 0)
		return map_errno(errno);
	if ((size_t)n < sizeof(*ip))
		return GMTP_EPROTO;
	ip = (const struct iphdr *)buf;
	ihl = (unsigned)ip->ihl * 4u;
	if (ihl < 20 || (size_t)n < ihl)
		return GMTP_EPROTO;
	if (ip->protocol != expect_proto)
		return GMTP_EAGAIN;
	if ((size_t)n - ihl > cap)
		return GMTP_EMSGSIZE;
	memcpy(inner, buf + ihl, (size_t)n - ihl);
	*len = (size_t)n - ihl;
	if (src)
		gmtp_addr_set_ipv4(src, (const uint8_t *)&ip->saddr);
	if (proto)
		*proto = ip->protocol;
	return GMTP_OK;
}

int relayd_gateway_recv(struct relayd_gateway *g, uint8_t *inner, size_t cap,
			size_t *len, struct gmtp_hal_addr *src, uint8_t *proto)
{
	struct raw_impl *impl;
	int rc = GMTP_EAGAIN;

	if (!g || !g->ready || !g->impl || !inner || !len)
		return GMTP_EINVAL;
	impl = (struct raw_impl *)g->impl;
	if (impl->fd100 >= 0) {
		rc = recv_one(impl->fd100, GMTP_IPPROTO_IANA, inner, cap, len,
			      src, proto);
		if (rc != GMTP_EAGAIN)
			return rc;
	}
	if (impl->fd254 >= 0) {
		rc = recv_one(impl->fd254, GMTP_IPPROTO_EXPERIMENTAL, inner,
			      cap, len, src, proto);
		if (rc != GMTP_EAGAIN)
			return rc;
	}
	return GMTP_EAGAIN;
}

int relayd_gateway_send(struct relayd_gateway *g,
			const struct gmtp_hal_addr *dst, uint8_t proto,
			const uint8_t *inner, size_t len)
{
	struct raw_impl *impl;
	struct gmtp_hal_addr c;
	int fd;
	struct sockaddr_in sa;
	ssize_t n;

	if (!g || !g->ready || !g->impl || !dst || !inner)
		return GMTP_EINVAL;
	gmtp_addr_canonical(&c, dst);
	if (c.family != GMTP_HAL_AF_INET4)
		return GMTP_ENOTSUP;
	impl = (struct raw_impl *)g->impl;
	if (proto == GMTP_IPPROTO_EXPERIMENTAL)
		fd = impl->fd254;
	else
		fd = impl->fd100;
	if (fd < 0)
		return GMTP_ENOTSUP;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	memcpy(&sa.sin_addr, c.bytes, 4);
	/* Kernel adds the IPv4 header from this host (spec 9.4). */
	n = sendto(fd, inner, len, 0, (struct sockaddr *)&sa, sizeof(sa));
	if (n < 0)
		return map_errno(errno);
	return GMTP_OK;
}
