/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
#include "gmtp/relay.h"

static void store_lock(struct gmtp_relay_store *s)
{
	if (s->lock_ready)
		gmtp_hal_lock(&s->lock);
}

static void store_unlock(struct gmtp_relay_store *s)
{
	if (s->lock_ready)
		gmtp_hal_unlock(&s->lock);
}

int gmtp_relay_store_init(struct gmtp_relay_store *s,
			  uint32_t flow_cap, uint32_t client_cap)
{
	gmtp_hal_memset(s, 0, sizeof(*s));
	if (flow_cap == 0 || client_cap == 0)
		return GMTP_EINVAL;
	s->flows = gmtp_hal_alloc((size_t)flow_cap * sizeof(*s->flows),
				  GMTP_HAL_ALLOC_MAY_SLEEP | GMTP_HAL_ALLOC_ZERO);
	s->clients = gmtp_hal_alloc((size_t)client_cap * sizeof(*s->clients),
				    GMTP_HAL_ALLOC_MAY_SLEEP | GMTP_HAL_ALLOC_ZERO);
	if (!s->flows || !s->clients) {
		gmtp_hal_free(s->flows);
		gmtp_hal_free(s->clients);
		s->flows = 0;
		s->clients = 0;
		return GMTP_ENOMEM;
	}
	s->flow_cap = flow_cap;
	s->client_cap = client_cap;
	if (gmtp_hal_lock_init(&s->lock) == GMTP_OK)
		s->lock_ready = 1;
	return GMTP_OK;
}

void gmtp_relay_store_destroy(struct gmtp_relay_store *s)
{
	if (!s)
		return;
	if (s->lock_ready) {
		gmtp_hal_lock_destroy(&s->lock);
		s->lock_ready = 0;
	}
	gmtp_hal_free(s->flows);
	gmtp_hal_free(s->clients);
	s->flows = 0;
	s->clients = 0;
}

static struct gmtp_flow_entry *flow_find(struct gmtp_relay_store *s,
					 const uint8_t *flowname)
{
	uint32_t i;

	for (i = 0; i < s->flow_cap; i++)
		if (s->flows[i].used &&
		    gmtp_flowname_eq(s->flows[i].flowname, flowname))
			return &s->flows[i];
	return 0;
}

struct gmtp_flow_entry *gmtp_relay_flow_lookup(struct gmtp_relay_store *s,
					       const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN])
{
	struct gmtp_flow_entry *f;

	store_lock(s);
	f = flow_find(s, flowname);
	store_unlock(s);
	return f;
}

struct gmtp_flow_entry *gmtp_relay_flow_add(struct gmtp_relay_store *s,
					    const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN],
					    const uint8_t *relay_id,
					    uint8_t max_nclients)
{
	struct gmtp_flow_entry *f, *slot = 0;
	uint32_t i;

	store_lock(s);
	f = flow_find(s, flowname);
	if (f) {
		store_unlock(s);
		return f;
	}
	for (i = 0; i < s->flow_cap; i++) {
		if (!s->flows[i].used) {
			slot = &s->flows[i];
			break;
		}
	}
	if (!slot) {
		store_unlock(s);
		return 0;
	}
	gmtp_hal_memset(slot, 0, sizeof(*slot));
	gmtp_flowname_copy(slot->flowname, flowname);
	if (relay_id)
		gmtp_hal_memcpy(slot->relay_id, relay_id, GMTP_WIRE_RELAY_ID_LEN);
	slot->max_nclients = max_nclients ? max_nclients
					  : GMTP_RELAY_DEFAULT_MAX_NCLIENTS;
	slot->reporter_slot = GMTP_RELAY_NO_REPORTER;
	slot->used = 1;
	s->nflows++;
	store_unlock(s);
	return slot;
}

int gmtp_relay_flow_remove(struct gmtp_relay_store *s,
			   const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN])
{
	struct gmtp_flow_entry *f;
	uint32_t i;

	store_lock(s);
	f = flow_find(s, flowname);
	if (!f) {
		store_unlock(s);
		return GMTP_ENOENT;
	}
	for (i = 0; i < s->client_cap; i++) {
		if (s->clients[i].used &&
		    gmtp_flowname_eq(s->clients[i].flowname, flowname)) {
			s->clients[i].used = 0;
			s->nclients--;
		}
	}
	f->used = 0;
	s->nflows--;
	store_unlock(s);
	return GMTP_OK;
}

static struct gmtp_client_entry *client_find(struct gmtp_relay_store *s,
					     const uint8_t *flowname,
					     const struct gmtp_hal_addr *addr,
					     uint16_t port)
{
	uint32_t i;

	for (i = 0; i < s->client_cap; i++)
		if (s->clients[i].used &&
		    gmtp_flowname_eq(s->clients[i].flowname, flowname) &&
		    s->clients[i].port == port &&
		    gmtp_addr_eq(&s->clients[i].addr, addr))
			return &s->clients[i];
	return 0;
}

struct gmtp_client_entry *gmtp_relay_client_add(struct gmtp_relay_store *s,
						const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN],
						const struct gmtp_hal_addr *addr,
						uint16_t port)
{
	struct gmtp_flow_entry *f;
	struct gmtp_client_entry *c, *slot = 0;
	uint32_t i;

	if (!addr) {
		return 0;
	}
	store_lock(s);
	f = flow_find(s, flowname);
	if (!f) {
		store_unlock(s);
		return 0;
	}
	c = client_find(s, flowname, addr, port);
	if (c) {
		store_unlock(s);
		return c;
	}
	for (i = 0; i < s->client_cap; i++) {
		if (!s->clients[i].used) {
			slot = &s->clients[i];
			break;
		}
	}
	if (!slot) {
		store_unlock(s);
		return 0;
	}
	gmtp_hal_memset(slot, 0, sizeof(*slot));
	gmtp_flowname_copy(slot->flowname, flowname);
	gmtp_addr_canonical(&slot->addr, addr);
	slot->port = port;
	slot->used = 1;
	f->nclients++;
	s->nclients++;
	store_unlock(s);
	return slot;
}

struct gmtp_client_entry *gmtp_relay_client_lookup(struct gmtp_relay_store *s,
						   const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN],
						   const struct gmtp_hal_addr *addr,
						   uint16_t port)
{
	struct gmtp_client_entry *c;

	store_lock(s);
	c = client_find(s, flowname, addr, port);
	store_unlock(s);
	return c;
}

int gmtp_relay_client_remove(struct gmtp_relay_store *s,
			     const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN],
			     const struct gmtp_hal_addr *addr, uint16_t port)
{
	struct gmtp_flow_entry *f;
	struct gmtp_client_entry *c;
	uint32_t slot;

	store_lock(s);
	c = client_find(s, flowname, addr, port);
	if (!c) {
		store_unlock(s);
		return GMTP_ENOENT;
	}
	slot = (uint32_t)(c - s->clients);
	f = flow_find(s, flowname);
	if (f) {
		if (f->reporter_slot == slot)
			f->reporter_slot = GMTP_RELAY_NO_REPORTER;
		if (f->nclients)
			f->nclients--;
	}
	c->used = 0;
	s->nclients--;
	store_unlock(s);
	return GMTP_OK;
}

struct gmtp_client_entry *gmtp_relay_elect(struct gmtp_relay_store *s,
					   const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN])
{
	struct gmtp_flow_entry *f;
	struct gmtp_client_entry *best = 0, *cur = 0;
	uint32_t i, best_i = 0;

	store_lock(s);
	f = flow_find(s, flowname);
	if (!f) {
		store_unlock(s);
		return 0;
	}
	if (f->reporter_slot != GMTP_RELAY_NO_REPORTER &&
	    f->reporter_slot < s->client_cap)
		cur = &s->clients[f->reporter_slot];
	if (cur && cur->used && cur->nchildren < f->max_nclients) {
		store_unlock(s);
		return cur;
	}
	for (i = 0; i < s->client_cap; i++) {
		struct gmtp_client_entry *c = &s->clients[i];

		if (!c->used || !gmtp_flowname_eq(c->flowname, flowname))
			continue;
		if (!best || c->nchildren < best->nchildren) {
			best = c;
			best_i = i;
		}
	}
	if (cur && cur->used)
		cur->is_reporter = 0;
	if (best) {
		best->is_reporter = 1;
		f->reporter_slot = best_i;
	} else {
		f->reporter_slot = GMTP_RELAY_NO_REPORTER;
	}
	store_unlock(s);
	return best;
}

enum gmtp_elect_code gmtp_relay_elect_request(struct gmtp_relay_store *s,
					      const uint8_t flowname[GMTP_WIRE_FLOWNAME_LEN],
					      const struct gmtp_hal_addr *addr,
					      uint16_t port, uint8_t max_nclients)
{
	struct gmtp_flow_entry *f;
	struct gmtp_client_entry *c, *rep;

	f = gmtp_relay_flow_lookup(s, flowname);
	if (!f)
		return GMTP_ELECT_REJECT;
	if (max_nclients && max_nclients < f->max_nclients)
		f->max_nclients = max_nclients;
	c = gmtp_relay_client_add(s, flowname, addr, port);
	if (!c)
		return GMTP_ELECT_REJECT;
	rep = gmtp_relay_elect(s, flowname);
	if (!rep)
		return GMTP_ELECT_REJECT;
	if (rep == c)
		return GMTP_ELECT_ACCEPT;
	if (rep->nchildren >= f->max_nclients)
		return GMTP_ELECT_PENDING;
	rep->nchildren++;
	return GMTP_ELECT_ACCEPT;
}
