/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * core.h - portable GMTP core instance (issue #61, ADR-0001 section 7).
 *
 * The core is a library of functions with no mutable global state. Every
 * object size needed for an embedded memory budget is recorded below.
 */
#ifndef GMTP_CORE_H
#define GMTP_CORE_H

#include "gmtp_hal.h"
#include "gmtp/wire.h"
#include "gmtp/fsm.h"
#include "gmtp/cc.h"
#include "gmtp/relay.h"
#include "gmtp/hash.h"
#include "gmtp/addr.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GMTP_CORE_DEFAULT_FLOWS    64
#define GMTP_CORE_DEFAULT_CLIENTS  256

struct gmtp_core_cfg {
	uint32_t max_flows;
	uint32_t max_clients;
};

struct gmtp_cc_registry {
	const struct gmtp_cc_ops *extra[GMTP_CC_MAX_EXTRA];
	uint32_t extra_use[GMTP_CC_MAX_EXTRA];
	uint32_t allowed[8];
	uint8_t cc_default;
};

struct gmtp_core {
	uint32_t hal_version;
	struct gmtp_core_cfg cfg;
	struct gmtp_relay_store relays;
	struct gmtp_cc_registry cc;
};

struct gmtp_core_sizes {
	uint32_t core;
	uint32_t conn;
	uint32_t flow;
	uint32_t client;
	uint32_t mcc;
	uint32_t ucc;
	uint32_t wire_pkt;
};

/* Fills *out with sizeof() of every core object type. */
void gmtp_core_object_sizes(struct gmtp_core_sizes *out);

int gmtp_core_create(const struct gmtp_core_cfg *cfg, struct gmtp_core **out);
void gmtp_core_destroy(struct gmtp_core *core);

#ifdef __cplusplus
}
#endif

#endif /* GMTP_CORE_H */
