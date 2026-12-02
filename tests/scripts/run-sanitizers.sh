#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build and run the GMTP tests with GCC and Clang, plain and with
# ASan+UBSan, and with TSan.
set -euo pipefail
HERE=$(cd "$(dirname "$0")/.." && pwd)
OUT=${OUT:-$HERE/../out/tests-san}
rc=0
for cc in gcc clang; do
	command -v "$cc" >/dev/null || { echo "skip $cc (not installed)"; continue; }
	for san in none address,undefined thread; do
		d="$OUT/$cc-${san//,/-}"
		echo "=== $cc sanitize=$san"
		args=(-DCMAKE_C_COMPILER="$cc")
		[ "$san" != none ] && args+=(-DGMTP_SANITIZE="$san")
		cmake -S "$HERE" -B "$d" "${args[@]}" >/dev/null
		cmake --build "$d" -j"$(nproc)" >/dev/null
		if ctest --test-dir "$d" --output-on-failure > "$d/ctest.log" 2>&1; then
			grep 'tests passed' "$d/ctest.log"
		else
			cat "$d/ctest.log"; rc=1
		fi
	done
done
exit $rc
