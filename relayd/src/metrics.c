/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
#include "gmtp/relayd.h"
#include "gmtp_hal.h"

#include <stdio.h>

int relayd_format_metrics(const struct relayd_metrics *m, char *buf,
			  size_t cap, int json)
{
	int n;

	if (!m || !buf || cap < 8)
		return GMTP_EINVAL;
	if (json) {
		n = snprintf(buf, cap,
			     "{"
			     "\"gmtp_trunk_copies_in\":%llu,"
			     "\"gmtp_fanout_copies_out\":%llu,"
			     "\"gmtp_bandwidth_saved_bytes_total\":%llu,"
			     "\"gmtp_active_flows\":%u,"
			     "\"gmtp_active_receivers\":%u,"
			     "\"gmtp_join_latency_ms\":%llu,"
			     "\"gmtp_join_latency_ms_sum\":%llu,"
			     "\"gmtp_join_latency_ms_count\":%llu,"
			     "\"gmtp_packet_loss_total\":%llu,"
			     "\"gmtp_continuity_ratio\":%.6f,"
			     "\"gmtp_cc_floor_excluded_total\":%llu,"
			     "\"gmtp_cc_l4s_classic_detected\":%llu,"
			     "\"gmtp_cc_events_total_ignored_select\":%llu,"
			     "\"gmtp_cc_events_total_failed_confirm\":%llu,"
			     "\"gmtp_cc_events_total_malformed\":%llu,"
			     "\"gmtp_cc_events_total_queue_drop\":%llu"
			     "}",
			     (unsigned long long)m->trunk_copies_in,
			     (unsigned long long)m->fanout_copies_out,
			     (unsigned long long)m->bandwidth_saved_bytes_total,
			     (unsigned)m->active_flows,
			     (unsigned)m->active_receivers,
			     (unsigned long long)m->join_latency_ms_last,
			     (unsigned long long)m->join_latency_ms_sum,
			     (unsigned long long)m->join_latency_ms_count,
			     (unsigned long long)m->packet_loss_total,
			     m->continuity_ratio,
			     (unsigned long long)m->cc_floor_excluded_total,
			     (unsigned long long)m->cc_l4s_classic_detected,
			     (unsigned long long)m->cc_events_ignored_select,
			     (unsigned long long)m->cc_events_failed_confirm,
			     (unsigned long long)m->cc_events_malformed,
			     (unsigned long long)m->cc_events_queue_drop);
	} else {
		n = snprintf(buf, cap,
			     "# TYPE gmtp_trunk_copies_in counter\n"
			     "# HELP gmtp_trunk_copies_in Media copies received on the trunk\n"
			     "gmtp_trunk_copies_in %llu\n"
			     "# TYPE gmtp_fanout_copies_out counter\n"
			     "# HELP gmtp_fanout_copies_out Media copies sent to receivers\n"
			     "gmtp_fanout_copies_out %llu\n"
			     "# TYPE gmtp_bandwidth_saved_bytes_total counter\n"
			     "# UNIT gmtp_bandwidth_saved_bytes_total bytes\n"
			     "# HELP gmtp_bandwidth_saved_bytes_total Bytes not repeated on the trunk\n"
			     "gmtp_bandwidth_saved_bytes_total %llu\n"
			     "# TYPE gmtp_active_flows gauge\n"
			     "# HELP gmtp_active_flows Flows currently in the relay table\n"
			     "gmtp_active_flows %u\n"
			     "# TYPE gmtp_active_receivers gauge\n"
			     "# HELP gmtp_active_receivers Receivers currently joined\n"
			     "gmtp_active_receivers %u\n"
			     "# TYPE gmtp_join_latency_ms gauge\n"
			     "# UNIT gmtp_join_latency_ms milliseconds\n"
			     "# HELP gmtp_join_latency_ms Last join latency (REQUEST to first DATA)\n"
			     "gmtp_join_latency_ms %llu\n"
			     "# TYPE gmtp_packet_loss_total counter\n"
			     "# HELP gmtp_packet_loss_total Sequence gaps observed on trunks\n"
			     "gmtp_packet_loss_total %llu\n"
			     "# TYPE gmtp_continuity_ratio gauge\n"
			     "# HELP gmtp_continuity_ratio Delivered packets over expected packets\n"
			     "gmtp_continuity_ratio %.6f\n"
			     "# TYPE gmtp_cc_floor_excluded_total counter\n"
			     "# HELP gmtp_cc_floor_excluded_total Reporter slots excluded for being below the floor\n"
			     "gmtp_cc_floor_excluded_total{leg=\"down\",role=\"tx\"} %llu\n"
			     "# TYPE gmtp_cc_l4s_classic_detected counter\n"
			     "# HELP gmtp_cc_l4s_classic_detected Classic-ECN bottleneck detections in L4S mode\n"
			     "gmtp_cc_l4s_classic_detected{leg=\"down\",role=\"tx\"} %llu\n"
			     "# TYPE gmtp_cc_events_total counter\n"
			     "# HELP gmtp_cc_events_total CC negotiation and queue events by reason\n"
			     "gmtp_cc_events_total{reason=\"ignored_select\"} %llu\n"
			     "gmtp_cc_events_total{reason=\"failed_confirm\"} %llu\n"
			     "gmtp_cc_events_total{reason=\"malformed\"} %llu\n"
			     "gmtp_cc_events_total{reason=\"queue_drop\"} %llu\n"
			     "# EOF\n",
			     (unsigned long long)m->trunk_copies_in,
			     (unsigned long long)m->fanout_copies_out,
			     (unsigned long long)m->bandwidth_saved_bytes_total,
			     (unsigned)m->active_flows,
			     (unsigned)m->active_receivers,
			     (unsigned long long)m->join_latency_ms_last,
			     (unsigned long long)m->packet_loss_total,
			     m->continuity_ratio,
			     (unsigned long long)m->cc_floor_excluded_total,
			     (unsigned long long)m->cc_l4s_classic_detected,
			     (unsigned long long)m->cc_events_ignored_select,
			     (unsigned long long)m->cc_events_failed_confirm,
			     (unsigned long long)m->cc_events_malformed,
			     (unsigned long long)m->cc_events_queue_drop);
	}
	if (n < 0 || (size_t)n >= cap)
		return GMTP_ENOBUFS;
	return n;
}
