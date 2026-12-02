#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build and run the GMTP tests for 32-bit (i686), 64-bit ARM (aarch64) and
# big-endian (s390x) Linux under qemu-user. Zero cost: runs on any x86_64
# Linux host or GitHub-hosted ubuntu runner.
#
# Needs: cmake, gcc-{i686,aarch64,s390x}-linux-gnu, qemu-user-static.
#   scripts/run-cross.sh [i686] [aarch64] [s390x]
set -euo pipefail
HERE=$(cd "$(dirname "$0")/.." && pwd)
OUT=${OUT:-$HERE/../out/tests-cross}
ARCHES=("$@")
[ ${#ARCHES[@]} -eq 0 ] && ARCHES=(i686 aarch64 s390x)
rc=0
for a in "${ARCHES[@]}"; do
	echo "=== $a"
	cmake -S "$HERE" -B "$OUT/$a" -DGMTP_FUZZ_RUNS=20000 \
		-DCMAKE_TOOLCHAIN_FILE="$HERE/cmake/$a-linux-gnu.cmake" >/dev/null
	cmake --build "$OUT/$a" -j"$(nproc)" >/dev/null
	ctest --test-dir "$OUT/$a" --output-on-failure || rc=1
done
exit $rc
