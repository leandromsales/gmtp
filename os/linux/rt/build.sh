#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build one kernel of the PREEMPT_RT matrix (docs/platforms/linux-rt.md,
# section 3) from the patched host tree:
#
#   os/linux/rt/build.sh K1|K2|K3|K4 [--out DIR] [--jobs N]
#
#   K1 rt-debug   gmtp + preempt-rt      + debug-locking
#   K2 dyn-debug  gmtp + preempt-dynamic + debug-locking
#   K3 rt-perf    gmtp + preempt-rt      + latency-tracing
#   K4 dyn-perf   gmtp + preempt-dynamic + latency-tracing
#
# Base x86_64_defconfig ("make defconfig"), as in the method. ci/kernel-build.sh
# also merges ci/kernel/gmtp.fragment (IP multicast, netem, CONFIG_WERROR
# off) and checks that every requested option survived olddefconfig.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../../.." && pwd)
ID=${1:-}; shift || true
C=$HERE/configs
case $ID in
K1) F=(gmtp preempt-rt debug-locking);;
K2) F=(gmtp preempt-dynamic debug-locking);;
K3) F=(gmtp preempt-rt latency-tracing);;
K4) F=(gmtp preempt-dynamic latency-tracing);;
*) echo "usage: $0 K1|K2|K3|K4 [--out DIR] [--jobs N]" >&2; exit 2;;
esac
args=()
for f in "${F[@]}"; do args+=(--fragment "$C/$f.fragment"); done
exec bash "$REPO/ci/kernel-build.sh" --arch x86_64 --target bzImage \
	--base defconfig "${args[@]}" --out "${OUT:-$REPO/out/rt-$ID}" "$@"
