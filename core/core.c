/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
#include "gmtp/core.h"

void gmtp_core_object_sizes(struct gmtp_core_sizes *out)
{
	out->core = (uint32_t)sizeof(struct gmtp_core);
	out->conn = (uint32_t)sizeof(struct gmtp_fsm_conn);
	out->flow = (uint32_t)sizeof(struct gmtp_flow_entry);
	out->client = (uint32_t)sizeof(struct gmtp_client_entry);
	out->mcc = (uint32_t)sizeof(struct gmtp_mcc);
	out->ucc = (uint32_t)sizeof(struct gmtp_ucc);
	out->wire_pkt = (uint32_t)sizeof(struct gmtp_wire_pkt);
}

int gmtp_core_create(const struct gmtp_core_cfg *cfg, struct gmtp_core **out)
{
	struct gmtp_core *c;
	struct gmtp_core_cfg local;
	int rc;

	if (!out)
		return GMTP_EINVAL;
	*out = 0;
	if (gmtp_hal_version() != GMTP_HAL_VERSION)
		return GMTP_ENOTSUP;
	local.max_flows = cfg && cfg->max_flows ? cfg->max_flows
						: GMTP_CORE_DEFAULT_FLOWS;
	local.max_clients = cfg && cfg->max_clients ? cfg->max_clients
						    : GMTP_CORE_DEFAULT_CLIENTS;
	c = gmtp_hal_alloc(sizeof(*c), GMTP_HAL_ALLOC_MAY_SLEEP | GMTP_HAL_ALLOC_ZERO);
	if (!c)
		return GMTP_ENOMEM;
	c->hal_version = gmtp_hal_version();
	c->cfg = local;
	gmtp_cc_registry_init(c);
	rc = gmtp_relay_store_init(&c->relays, local.max_flows, local.max_clients);
	if (rc != GMTP_OK) {
		gmtp_hal_free(c);
		return rc;
	}
	*out = c;
	return GMTP_OK;
}

void gmtp_core_destroy(struct gmtp_core *core)
{
	if (!core)
		return;
	gmtp_relay_store_destroy(&core->relays);
	gmtp_hal_free(core);
}
