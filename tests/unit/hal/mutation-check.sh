#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
#
# mutation-check.sh - does every violation() check of the reference mock have
# a test that fails without it?
#
# For each single-line "violation(...);" statement in hal/mock/gmtp_hal_mock.c
# the script replaces the statement by an empty one, rebuilds
# tests/unit/hal/test_hal_mock.c against the mutated mock and runs it. A
# mutant that still passes ("survives") is a check without a negative test.
# Usage: sh tests/unit/hal/mutation-check.sh [repo-root]; CC selects the
# compiler (default cc). Exit 0 when no mutant survives, 1 otherwise, 2 on
# an error. Not part of `make -C hal check` (about one build per check).
set -u

ROOT=${1:-$(cd "$(dirname "$0")/../../.." && pwd)}
CC=${CC:-cc}
MOCK=$ROOT/hal/mock/gmtp_hal_mock.c
TEST=$ROOT/tests/unit/hal/test_hal_mock.c
if [ ! -f "$MOCK" ] || [ ! -f "$TEST" ]; then
	echo "mutation-check: bad root $ROOT" >&2
	exit 2
fi
TMP=$(mktemp -d) || exit 2
trap 'rm -rf "$TMP"' EXIT HUP INT TERM

build_run() { # $1 = mock source; returns the test's exit status
	$CC -std=c11 -w -I"$ROOT/hal/include" -I"$ROOT/hal/mock" "$1" "$TEST" -o "$TMP/t" 2>/dev/null || return 99
	"$TMP/t" >/dev/null 2>&1
}

build_run "$MOCK" || { echo "mutation-check: unmutated mock does not pass" >&2; exit 2; }

total=0
survivors=0
LINES=$(grep -nE '^[[:space:]]*violation\(.*\);[[:space:]]*$' "$MOCK" | cut -d: -f1)
for n in $LINES; do
	sed "${n}s/violation(.*);/;/" "$MOCK" >"$TMP/mock.c"
	total=$((total + 1))
	build_run "$TMP/mock.c"
	rc=$?
	if [ "$rc" -eq 0 ]; then
		survivors=$((survivors + 1))
		echo "SURVIVED line $n: $(sed -n "${n}p" "$MOCK" | sed 's/^[[:space:]]*//')"
	fi
done
echo "mutation-check: $total mutants, $survivors survived"
[ "$survivors" -eq 0 ]
