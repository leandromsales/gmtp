#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Scan guest dmesg files for the reports of docs/platforms/linux-rt.md
# section 5.3. Every kernel WARNING counts, not only those in net/gmtp:
# Linux 7.3 prints "WARNING: net/netfilter/core.c:652 at nf_hook_slow..."
# (file first), and a GMTP hook can trigger a WARN in core code. Prints every match; exit 1 if any unlisted match is found.
#
#   os/linux/rt/scan-dmesg.sh FILE...
#
# Known noise is listed in os/linux/rt/known-noise.txt (one extended regex
# per line, with a comment saying why); matched lines are reported as
# "known" and never hidden.
set -uo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
PAT='possible circular locking dependency|inconsistent lock state|possible recursive locking|BUG: sleeping function called from invalid context|BUG: scheduling while atomic|Invalid wait context|BUG: KASAN:|WARNING: |rcu: INFO: rcu_(preempt|sched) detected stalls|rcu_sched self-detected stall|ODEBUG:|Voluntary context switch within RCU read-side critical section|BUG: workqueue lockup|DEBUG_LOCKS_WARN_ON'
NOISE=$HERE/known-noise.txt
rc=0
for f in "$@"; do
	while IFS= read -r line; do
		known=""
		if [ -f "$NOISE" ]; then
			while IFS= read -r re; do
				case $re in ''|'#'*) continue;; esac
				if printf '%s\n' "$line" | grep -Eq -- "$re"; then known=$re; break; fi
			done < "$NOISE"
		fi
		if [ -n "$known" ]; then
			printf 'known  %s: %s\n' "$(basename "$f")" "$line"
		else
			printf 'REPORT %s: %s\n' "$(basename "$f")" "$line"; rc=1
		fi
	done < <(grep -E -- "$PAT" "$f" 2>/dev/null)
done
[ $rc = 0 ] && echo "scan-dmesg: no unlisted reports in $# file(s)"
exit $rc
