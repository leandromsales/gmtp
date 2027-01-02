/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * relay.h - flow, client and reporter tables plus reporter election (#61).
 * Tables live in a gmtp_relay_store allocated through the HAL. Lock rank
 * is (1) the store lock, matching ADR-0001 section 8.
 */
#ifndef GMTP_RELAY_H
#define GMTP_RELAY_H

#include "gmtp_hal.h"
#include "gmtp/wire.h"
#include "gmtp/hash.h"
#include "gmtp/addr.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GMTP_RELAY_NO_REPORTER  0xffffffffu
#define GMTP_RELAY_DEFAULT_MAX_NCLIENTS 6

enum gmtp_elect_code {
	GMTP_ELECT_ACCEPT = 0,
	GMTP_ELECT_REJECT = 1,
	GMTP_ELECT_PENDING = 2
};

struct gmtp_flow_entry {
	uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN];
	uint8_t relay_id[GMTP_WIRE_RELAY_ID_LEN];
	uint8_t nclients;
	uint8_t max_nclients;
	uint32_t reporter_slot; /* GMTP_RELAY_NO_REPORTER, or index into the client table */
	uint8_t used;
	uint32_t seq;
};

struct gmtp_client_entry {
	uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN];
	struct gmtp_hal_addr addr; /* canonical IPv4 or IPv6 (#63) */
	uint16_t port;
	uint8_t is_reporter;
	uint8_t nchildren;
	uint8_t used;
};

struct gmtp_relay_store {
	gmtp_hal_lock_t lock;
	struct gmtp_flow_entry *flows;
	struct gmtp_client_entry *clients;
	uint32_t flow_cap;
	uint32_t client_cap;
	uint32_t nflows;
	uint32_t nclients;
	uint8_t lock_ready;
};

int gmtp_relay_store_init(struct gmtp_relay_store *s,
			  uint32_t flow_cap, uint32_t client_cap);
void gmtp_relay_store_destroy(struct gmtp_relay_store *s);

struct gmtp_flow_entry *gmtp_relay_flow_lookup(struct gmtp_relay_store *s,
					       const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN]);
struct gmtp_flow_entry *gmtp_relay_flow_add(struct gmtp_relay_store *s,
					    const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN],
					    const uint8_t *relay_id,
					    uint8_t max_nclients);
int gmtp_relay_flow_remove(struct gmtp_relay_store *s,
			   const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN]);

struct gmtp_client_entry *gmtp_relay_client_add(struct gmtp_relay_store *s,
						const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN],
						const struct gmtp_hal_addr *addr,
						uint16_t port);
struct gmtp_client_entry *gmtp_relay_client_lookup(struct gmtp_relay_store *s,
						   const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN],
						   const struct gmtp_hal_addr *addr,
						   uint16_t port);
int gmtp_relay_client_remove(struct gmtp_relay_store *s,
			     const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN],
			     const struct gmtp_hal_addr *addr, uint16_t port);

/*
 * Choose (or refresh) a reporter for the flow. Returns the elected client,
 * or NULL if the flow has no clients.
 */
struct gmtp_client_entry *gmtp_relay_elect(struct gmtp_relay_store *s,
					   const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN]);

/* ELECT_REQUEST handling: accept if the flow can take this reporter. */
enum gmtp_elect_code gmtp_relay_elect_request(struct gmtp_relay_store *s,
					      const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN],
					      const struct gmtp_hal_addr *addr,
					      uint16_t port, uint8_t max_nclients);

#ifdef __cplusplus
}
#endif

#endif /* GMTP_RELAY_H */
