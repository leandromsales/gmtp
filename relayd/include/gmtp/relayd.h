/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * relayd.h - portable user-space GMTP relay/cache daemon and
 * IP-100/UDP gateway (issue #65, ADR-0001).
 */
#ifndef GMTP_RELAYD_H
#define GMTP_RELAYD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RELAYD_VERSION_STRING "0.1.0"
#define RELAYD_FLOWNAME_LEN   16
#define RELAYD_RELAY_ID_LEN   16
#define RELAYD_MAX_ALLOW      64
#define RELAYD_HOST_LEN       256

enum relayd_log_level {
	RELAYD_LOG_ERROR = 0,
	RELAYD_LOG_WARN,
	RELAYD_LOG_INFO,
	RELAYD_LOG_DEBUG
};

struct relayd_config {
	char listen_host[RELAYD_HOST_LEN];
	uint16_t listen_port;
	char metrics_host[RELAYD_HOST_LEN];
	uint16_t metrics_port;
	int gateway_iana;          /* 1 = bridge IP protocol 100 (Linux) */
	int gateway_experimental;  /* 1 = also bridge GMTP_IPPROTO_EXPERIMENTAL (off) */
	int unicast_fanout;        /* 1 = unicast tree (default) */
	char mcast_group[64];      /* optional IPv4 multicast egress */
	uint16_t mcast_port;
	char mcast6_group[128];    /* optional IPv6 multicast egress */
	uint16_t mcast6_port;
	char upstream_host[RELAYD_HOST_LEN];
	uint16_t upstream_port;
	uint32_t max_flows;
	uint32_t max_clients;
	uint8_t relay_id[RELAYD_RELAY_ID_LEN];
	int has_relay_id;
	int log_level;
	char allow_peer[RELAYD_MAX_ALLOW][64];
	unsigned n_allow_peer;
	char allow_target[RELAYD_MAX_ALLOW][64];
	unsigned n_allow_target;
	uint8_t allow_flow[RELAYD_MAX_ALLOW][RELAYD_FLOWNAME_LEN];
	unsigned n_allow_flow;
	uint8_t cc_up_prefer[8];
	uint8_t n_cc_up_prefer;
	uint8_t cc_down_prefer[8];
	uint8_t n_cc_down_prefer;
	uint8_t cc_allowed[8];
	uint8_t n_cc_allowed;
	uint8_t cc_ecn;                 /* 0 off, 1 classic, 2 l4s */
	char cc_params[256];
};

struct relayd_metrics {
	uint64_t trunk_copies_in;
	uint64_t fanout_copies_out;
	uint64_t bandwidth_saved_bytes_total;
	uint64_t packet_loss_total;
	uint32_t active_flows;
	uint32_t active_receivers;
	uint64_t join_latency_ms_sum;
	uint64_t join_latency_ms_count;
	uint64_t join_latency_ms_last;
	double continuity_ratio;
	uint64_t cc_floor_excluded_total;
	uint64_t cc_l4s_classic_detected;
	uint64_t cc_events_ignored_select;
	uint64_t cc_events_failed_confirm;
	uint64_t cc_events_malformed;
	uint64_t cc_events_queue_drop;
};

void relayd_config_default(struct relayd_config *c);
int relayd_config_load(struct relayd_config *c, const char *path);
int relayd_config_parse_gateway(struct relayd_config *c, const char *val);

struct relayd;

struct relayd *relayd_new(const struct relayd_config *c);
int relayd_start(struct relayd *r);
uint16_t relayd_listen_port(const struct relayd *r);
uint16_t relayd_metrics_port(const struct relayd *r);
int relayd_step(struct relayd *r, int timeout_ms);
int relayd_run(struct relayd *r);
void relayd_request_stop(struct relayd *r);
void relayd_free(struct relayd *r);

int relayd_metrics_snapshot(struct relayd *r, struct relayd_metrics *out);
int relayd_metrics_render(struct relayd *r, char *buf, size_t cap, int json);
int relayd_format_metrics(const struct relayd_metrics *m, char *buf,
			  size_t cap, int json);

/*
 * Inject a native GMTP inner packet (IP payload, no IP header) as if it
 * had arrived on the kernel-to-UDP gateway. Used by the Linux raw-IP
 * backend and by tests. ipproto is GMTP_IPPROTO_IANA or
 * GMTP_IPPROTO_EXPERIMENTAL.
 */
int relayd_inject_native(struct relayd *r, uint8_t family,
			 const uint8_t *addr, uint8_t ipproto,
			 const uint8_t *inner, size_t inner_len);

int relayd_gateway_native_to_udp(const uint8_t *inner, size_t inner_len,
				 uint8_t origin_family,
				 const uint8_t *origin_addr, uint8_t origin_proto,
				 uint8_t *out, size_t cap, size_t *out_len);
int relayd_gateway_udp_to_native(const uint8_t *udp_payload, size_t len,
				 uint8_t *inner_out, size_t cap, size_t *out_len);

#ifdef __cplusplus
}
#endif

#endif /* GMTP_RELAYD_H */
