#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# check-core-hygiene.sh - CI guard rules of ADR-0001 (docs/architecture/
# multi-os.md, section 9) for the portable core and the HAL contract.
#
# Usage: tests/ci/check-core-hygiene.sh [repo-root]
# Exit status: 0 when clean, 1 when a rule is broken. Directories that do
# not exist yet (core/ before issue #61) are skipped, not failed.
#
# Requires POSIX sh, find and a grep -E that understands \b (GNU grep,
# as on the Linux CI runner of #68). It is a source check, so one runner
# is enough for every target OS.

set -u
ROOT=${1:-$(cd "$(dirname "$0")/../.." && pwd)}
cd "$ROOT" || exit 2

fail=0
report() { # rule file:line text
	printf 'core-hygiene: %s: %s\n' "$1" "$2"
	fail=1
}

scan() { # rule regex files...
	rule=$1; re=$2; shift 2
	[ $# -eq 0 ] && return 0
	grep -nE "$re" "$@" /dev/null 2>/dev/null | while IFS= read -r hit; do
		printf 'core-hygiene: %s: %s\n' "$rule" "$hit"
	done | grep . && fail=1
	return 0
}

c_files() { # dir
	[ -d "$1" ] || return 0
	find "$1" -type f \( -name '*.c' -o -name '*.h' \) | sort
}

# Portable trees: core/ and the OS-free framing in transport/ (ADR 4.2).
CORE_FILES=$( { c_files core; c_files transport; } )
HAL_HDRS=$(c_files hal/include)

# R1: core/ and transport/ have no angle-bracket includes and no includes of os/ or lib/.
# shellcheck disable=SC2086
scan R1-include-angle '^[[:space:]]*#[[:space:]]*include[[:space:]]*<' $CORE_FILES
# shellcheck disable=SC2086
scan R1-include-os '^[[:space:]]*#[[:space:]]*include[[:space:]]*"(\.\./)*(os|lib|relayd|gst|transport)/' $CORE_FILES

# R2: the HAL header includes only the environment headers of section 6.1.
for f in $HAL_HDRS; do
	bad=$(grep -nE '^[[:space:]]*#[[:space:]]*include[[:space:]]*<' "$f" |
	      grep -vE '<(stdbool|stddef|stdint|string)\.h>|<linux/(types|stddef|string)\.h>')
	[ -n "$bad" ] && report R2-hal-include "$f: $bad"
done

# R3: no OS, kernel or libc identifiers in core/.
FORBIDDEN='\b(sk_buff|sock|spinlock_t|spin_lock[a-z_]*|rwlock_t|rcu_[a-z_]+|jiffies|HZ|GFP_[A-Z]+|kmalloc|kzalloc|kfree|kmem_cache[a-z_]*|vmalloc|printk|pr_(info|debug|err|warn|warning)|nf_[a-z_]+|NF_[A-Z_]+|ktime_[a-z_]+|timer_list|mod_timer|timer_setup|malloc|calloc|realloc|printf|fprintf|errno|sockaddr[a-z_0-9]*|__be(16|32|64)|__le(16|32|64)|__u(8|16|32|64)|u(8|16|32|64)|s(8|16|32|64)|EXPORT_SYMBOL[A-Z_]*|MODULE_[A-Z_]+|float|double|_Atomic|setjmp|longjmp)\b'
# shellcheck disable=SC2086
scan R3-forbidden-identifier "$FORBIDDEN" $CORE_FILES
# shellcheck disable=SC2086
scan R3-forbidden-identifier '(^|[^A-Za-z_0-9])free[[:space:]]*\(' $CORE_FILES

# R4: no bitfields and no packed attributes in core/ (wire formats are
# encoded with explicit shifts and byte copies, issue #24).
# shellcheck disable=SC2086
scan R4-bitfield '^[[:space:]]*[A-Za-z_][A-Za-z_0-9[:space:]]*[[:space:]][A-Za-z_][A-Za-z_0-9]*[[:space:]]*:[[:space:]]*[0-9]+[[:space:]]*[;,]' $CORE_FILES
# shellcheck disable=SC2086
scan R4-packed '__packed|__attribute__[[:space:]]*\(\([[:space:]]*packed|#[[:space:]]*pragma[[:space:]]+pack' $CORE_FILES

# R5: every file under core/ and hal/ starts with an SPDX line.
for f in $CORE_FILES $(c_files hal); do
	head -n 2 "$f" | grep -q 'SPDX-License-Identifier:' ||
		report R5-spdx "$f: missing SPDX-License-Identifier in the first two lines"
done

# R6: header guards are GMTP_*_H.
# shellcheck disable=SC2086
for f in $(printf '%s\n' $CORE_FILES $HAL_HDRS | grep '\.h$'); do
	grep -qE '^#ifndef[[:space:]]+GMTP_[A-Z0-9_]+_H$' "$f" ||
		report R6-guard "$f: header guard must be #ifndef GMTP_<NAME>_H"
done

# R7: the IP protocol number is defined in one place only
# (core/include/gmtp/proto.h, issue #59); no literal 254 or 100 next to
# IPPROTO in core/.
# shellcheck disable=SC2086,SC2046
scan R7-proto-literal 'IPPROTO[A-Z_]*[[:space:]]+(254|100)\b' $(printf '%s\n' $CORE_FILES | grep -v '^core/include/gmtp/proto\.h$')

if [ "$fail" -ne 0 ]; then
	echo "core-hygiene: FAILED (see docs/architecture/multi-os.md section 9)"
	exit 1
fi
ncore=$(printf '%s\n' "$CORE_FILES" | grep -c .)
nhal=$(printf '%s\n' "$HAL_HDRS" | grep -c .)
echo "core-hygiene: OK (core: $ncore files, hal headers: $nhal files)"
