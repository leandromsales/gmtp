#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# hygiene-selftest.sh - prove that tests/ci/check-core-hygiene.sh catches
# every rule and has no false positives on the traps in
# tests/ci/fixtures/hygiene/ (see the README there).
#
# Usage: tests/ci/hygiene-selftest.sh   (HYGIENE_CC selects the compiler)
# Exit status: 0 when every case behaves as expected, 1 otherwise.

set -u
LC_ALL=C
export LC_ALL

HERE=$(cd "$(dirname "$0")" && pwd) || exit 2
ROOT=$(cd "$HERE/../.." && pwd) || exit 2
CHECK=$HERE/check-core-hygiene.sh
FIX=$HERE/fixtures/hygiene
TMP=$(mktemp -d "${TMPDIR:-/tmp}/hygiene-selftest.XXXXXX") || exit 2
trap 'rm -rf "$TMP"' EXIT HUP INT TERM

bad=0

# hits OUTPUT -> "RULE FILE" per reported hit, sorted
hits() {
	sed -n 's/^core-hygiene: \(R[0-9][A-Za-z0-9-]*\): \([^:]*\):.*/\1 \2/p' "$1" | sort
}

# expect NAME ROOT EXIT [EXPECTED-FILE]
expect() {
	sh "$CHECK" "$2" > "$TMP/$1.out" 2>&1
	rc=$?
	if [ "$rc" -ne "$3" ]; then
		echo "hygiene-selftest: $1: exit $rc, expected $3"
		sed 's/^/    /' "$TMP/$1.out"
		bad=1
		return
	fi
	if [ $# -ge 4 ]; then
		hits "$TMP/$1.out" > "$TMP/$1.got"
		sort "$4" > "$TMP/$1.exp"
		if ! cmp -s "$TMP/$1.got" "$TMP/$1.exp"; then
			echo "hygiene-selftest: $1: hits differ (- expected, + got)"
			diff "$TMP/$1.exp" "$TMP/$1.got" | sed 's/^/    /'
			bad=1
			return
		fi
	fi
	echo "hygiene-selftest: $1: OK (exit $rc)"
}

with_hal() { # fixture-name -> copy with the real HAL header
	cp -R "$FIX/$1" "$TMP/$1"
	mkdir -p "$TMP/$1/hal/include"
	cp "$ROOT/hal/include/gmtp_hal.h" "$TMP/$1/hal/include/"
}

with_hal bad
with_hal good
with_hal bad-m32
cp -R "$FIX/bad-hal" "$TMP/bad-hal"
mkdir -p "$TMP/no-hal/core/include/gmtp"
cp "$FIX/good/core/include/gmtp/proto.h" "$TMP/no-hal/core/include/gmtp/"
printf 'R2-hal-missing hal/include/gmtp_hal.h\n' > "$TMP/no-hal.expected"

expect bad "$TMP/bad" 1 "$FIX/bad.expected"
expect bad-hal "$TMP/bad-hal" 1 "$FIX/bad-hal.expected"
expect good "$TMP/good" 0
expect no-hal "$TMP/no-hal" 1 "$TMP/no-hal.expected"
# -m32 pass: needs a compiler that accepts -m32 (not every host has one).
CCX=${HYGIENE_CC:-${CC:-cc}}
if "$CCX" -ffreestanding -nostdinc -m32 -c -x c /dev/null -o "$TMP/m32probe.o" >/dev/null 2>&1; then
	HYGIENE_M32=1
	export HYGIENE_M32
	expect bad-m32 "$TMP/bad-m32" 1 "$FIX/bad-m32.expected"
	unset HYGIENE_M32
else
	echo "hygiene-selftest: bad-m32: SKIPPED ($CCX does not accept -m32)"
fi
expect bad-root "$TMP/does-not-exist" 2

# Every rule must be exercised by at least one expected hit.
for r in R1-include-angle R1-include-next R1-include-macro R1-include-abs \
	 R1-include-os R1-include-osdir R1-include-libc R1-include-dotdot \
	 R1-include-tree R2-hal-include \
	 R2-hal-missing R3-forbidden-identifier R4-bitfield R4-packed \
	 R5-spdx R6-guard R7-proto-literal R8-freestanding-compile \
	 R9-symbols R9-data; do
	cat "$FIX/bad.expected" "$FIX/bad-hal.expected" "$TMP/no-hal.expected" |
		grep -q "^$r " || { echo "hygiene-selftest: no fixture for $r"; bad=1; }
done

if [ "$bad" -ne 0 ]; then
	echo "hygiene-selftest: FAILED"
	exit 1
fi
echo "hygiene-selftest: all cases passed"
