#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Line coverage of the portable Profile 1 codec (core/wire/wire.c) with GCC
# --coverage and gcov. Fails below MIN_COVERAGE percent.
#   scripts/coverage.sh [MIN_COVERAGE]   (default 90)
set -euo pipefail
HERE=$(cd "$(dirname "$0")/.." && pwd)
OUT=${OUT:-$HERE/../out/tests-coverage}
MIN=${1:-90}
rm -rf "$OUT"
cmake -S "$HERE" -B "$OUT" -DGMTP_COVERAGE=ON -DCMAKE_C_COMPILER=gcc >/dev/null
cmake --build "$OUT" -j"$(nproc)" >/dev/null
ctest --test-dir "$OUT" --output-on-failure >/dev/null
# Prefer the gmtp_core object. libgmtp (and other users of core/wire)
# produce additional wire.c.gcda files that only cover library paths and
# would fail the 90% codec gate if picked first.
obj=$(find "$OUT" -name 'wire.c.gcda' | awk '/gmtp_core/{print; found=1; exit} {first=$0} END{if(!found && first) print first}')
[ -n "$obj" ] || { echo "no coverage data" >&2; exit 1; }
line=$(cd "$(dirname "$obj")" && gcov -n -o . "$(basename "$obj")" 2>/dev/null |
	awk '/^File .*wire\.c/{f=1} f&&/^Lines executed/{print; exit}')
echo "core/wire/wire.c: $line"
pct=$(echo "$line" | sed -E 's/Lines executed:([0-9.]+)%.*/\1/')
awk -v p="$pct" -v m="$MIN" 'BEGIN { if (p + 0 < m + 0) { printf "coverage %.2f%% below %d%%\n", p, m; exit 1 } else { printf "coverage %.2f%% >= %d%%: OK\n", p, m } }'
