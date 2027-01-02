/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
#include "gateway.h"

#include "gmtp_hal.h"

int relayd_gateway_available(void)
{
	return 0;
}

int relayd_gateway_open(struct relayd_gateway *g, int want_iana,
			int want_experimental)
{
	if (!g)
		return GMTP_EINVAL;
	g->want_iana = want_iana;
	g->want_experimental = want_experimental;
	g->ready = 0;
	g->impl = 0;
	g->nhandles = 0;
	if (!want_iana && !want_experimental)
		return GMTP_OK;
	return GMTP_ENOTSUP;
}

void relayd_gateway_close(struct relayd_gateway *g)
{
	if (!g)
		return;
	g->ready = 0;
	g->impl = 0;
	g->nhandles = 0;
}

int relayd_gateway_recv(struct relayd_gateway *g, uint8_t *inner, size_t cap,
			size_t *len, struct gmtp_hal_addr *src, uint8_t *proto)
{
	(void)g;
	(void)inner;
	(void)cap;
	(void)len;
	(void)src;
	(void)proto;
	return GMTP_ENOTSUP;
}

int relayd_gateway_send(struct relayd_gateway *g,
			const struct gmtp_hal_addr *dst, uint8_t proto,
			const uint8_t *inner, size_t len)
{
	(void)g;
	(void)dst;
	(void)proto;
	(void)inner;
	(void)len;
	return GMTP_ENOTSUP;
}
