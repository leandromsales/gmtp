/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
#ifndef RELAYD_GATEWAY_H
#define RELAYD_GATEWAY_H

#include "gmtp/addr.h"
#include "gmtp/relayd.h"

#include <stddef.h>
#include <stdint.h>

#define RELAYD_GW_MAX_SOCKS 2

struct relayd_gateway {
	int want_iana;
	int want_experimental;
	int ready;
	void *impl;
	intptr_t handles[RELAYD_GW_MAX_SOCKS];
	unsigned nhandles;
};

int relayd_gateway_available(void);
int relayd_gateway_open(struct relayd_gateway *g, int want_iana,
			int want_experimental);
void relayd_gateway_close(struct relayd_gateway *g);
int relayd_gateway_recv(struct relayd_gateway *g, uint8_t *inner, size_t cap,
			size_t *len, struct gmtp_hal_addr *src, uint8_t *proto);
int relayd_gateway_send(struct relayd_gateway *g,
			const struct gmtp_hal_addr *dst, uint8_t proto,
			const uint8_t *inner, size_t len);

#endif
