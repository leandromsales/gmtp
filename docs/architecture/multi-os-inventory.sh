#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# multi-os-inventory.sh - reproduce the "Inventory" column of ADR-0001
# section 1.2 (docs/architecture/multi-os.md). Each count is the number of
# lines matched by `grep -rInE PATTERN` over gmtp/common/net/gmtp plus the
# three host-only files; it sizes the work, it is not a call count.
#
# Usage: sh docs/architecture/multi-os-inventory.sh [repo-root]

set -eu
cd "${1:-$(dirname "$0")/../..}"
LC_ALL=C
export LC_ALL

set -- gmtp/common/net/gmtp gmtp/host/net/gmtp/gmtp.h \
	gmtp/host/net/gmtp/ipv4.c gmtp/host/net/gmtp/proto.c

# r LABEL PATTERN FILES...: one Markdown row ("|" escaped in the pattern)
r() {
	label=$1; pat=$2; shift 2
	n=$(grep -rInE "$pat" "$@" 2>/dev/null | wc -l | tr -d ' ')
	# shellcheck disable=SC2016 # the backquotes are Markdown
	printf '| %s | %s | `%s` |\n' "$label" "$n" \
		"$(printf '%s' "$pat" | sed 's/|/\\|/g')"
}

echo "| Row | Lines | Pattern |"
echo "| --- | --- | --- |"
r "Protocol registration" 'proto_register|inet_add_protocol|inet_register_protosw|inet_del_protocol|inet_unregister_protosw' "$@"
r "Connection-socket machinery" 'inet_csk_[a-z_]+|inet_hash|reqsk_|request_sock|inet_twsk|time_wait' "$@"
r "Packet buffers: alloc/clone/copy" 'alloc_skb|skb_clone|skb_copy' "$@"
r "Packet buffers: push/put/pull/reserve" 'skb_(push|put|pull|reserve)\(' "$@"
r "Timers" 'timer_list|timer_setup|mod_timer|sk_reset_timer|inet_csk_reset_xmit_timer|timer_delete|del_timer' "$@"
r "Time: jiffies" 'jiffies' "$@"
r "Time: ktime_get_real" 'ktime_get_real' "$@"
r "Memory" 'kmalloc|kzalloc|kfree|kmem_cache' "$@"
r "Memory: GFP_ATOMIC" 'GFP_ATOMIC' "$@"
r "Memory: GFP_KERNEL" 'GFP_KERNEL' "$@"
r "Locks" 'spin_lock' "$@"
r "RCU" 'rcu' "$@"
r "Deferred work" 'INIT_WORK|schedule_work|queue_work|gmtp_mc_join_worker' "$@"
r "Randomness" 'get_random_bytes|get_random_u32|secure_gmtp_sequence_number' "$@"
r "Multicast" 'ip_mc_join_group|ip_mc_leave_group' "$@"
r "On-path hooks" 'nf_register_net_hook|nf_unregister_net_hook|NF_INET_(PRE_ROUTING|LOCAL_IN|LOCAL_OUT|POST_ROUTING)' "$@"
r "Verdict NF_ACCEPT" 'NF_ACCEPT' "$@"
r "Verdict NF_DROP" 'NF_DROP' "$@"
r "Verdict NF_STOLEN" 'NF_STOLEN' "$@"
r "Verdict NF_REPEAT" 'NF_REPEAT' "$@"
r "Logging" 'printk|pr_(info|debug|err|warn|warning|notice|crit|alert|emerg|cont)|gmtp_print[a-z_]*' "$@"
r "IPv6" 'ipv6|in6_addr' "$@"
