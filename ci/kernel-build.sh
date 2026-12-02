#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build the GMTP host kernel tree for CI (#68) and local checks.
#
#   ci/kernel-build.sh [--arch x86_64|i386|arm64] [--target gmtp|bzImage]
#                      [--fragment FILE]... [--base qemu-demo|defconfig]
#                      [--out DIR] [--jobs N]
#
# --target gmtp     compiles only net/gmtp (after "make prepare"): fast,
#                   any architecture, used for the cross-compilation checks.
# --target bzImage  builds a bootable x86_64 kernel for the QEMU interop
#                   runs (app/gstreamer/demo/run-qemu-demo.sh).
# --base qemu-demo  starts from ci/kernel/x86_64-qemu-demo.kconfig, the
#                   config of the PR #57 QEMU demo (x86_64 only);
#                   defconfig starts from "make defconfig" of --arch.
# ci/kernel/gmtp.fragment is always merged; add e.g.
# --fragment ci/kernel/ipproto-254.fragment for the #59 compat build.
#
# The kernel tree comes from linux/checkout-trees.sh --host (pinned SHA).
# Writes $OUT/build.log and $OUT/gmtp-warnings.txt (warnings in net/gmtp).
set -euo pipefail
REPO=$(cd "$(dirname "$0")/.." && pwd)
TREE=$REPO/linux/host/linux-net-next-latest
ARCH=x86_64; TARGET=gmtp; BASE=""; OUT=""; JOBS=$(nproc)
FRAGS=("$REPO/ci/kernel/gmtp.fragment")
while [ $# -gt 0 ]; do
	case $1 in
	--arch) ARCH=$2; shift 2;;
	--target) TARGET=$2; shift 2;;
	--fragment) FRAGS+=("$(cd "$(dirname "$2")" && pwd)/$(basename "$2")"); shift 2;;
	--base) BASE=$2; shift 2;;
	--out) OUT=$2; shift 2;;
	--jobs) JOBS=$2; shift 2;;
	*) echo "unknown argument $1" >&2; exit 2;;
	esac
done
[ -n "$BASE" ] || { [ "$ARCH" = x86_64 ] && BASE=qemu-demo || BASE=defconfig; }
OUT=${OUT:-$REPO/out/kernel-$ARCH-$TARGET}
mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd)

case $ARCH in
x86_64) KARCH=x86_64; CROSS="";;
i386) KARCH=i386; CROSS="";;
arm64) KARCH=arm64; CROSS=${CROSS_COMPILE:-aarch64-linux-gnu-};;
*) echo "unsupported --arch $ARCH" >&2; exit 2;;
esac
MK=(make -C "$TREE" O="$OUT" ARCH="$KARCH" CROSS_COMPILE="$CROSS" -j"$JOBS")

if [ ! -f "$TREE/Makefile" ]; then
	"$REPO/linux/checkout-trees.sh" --host
fi
# Always (re)link net/gmtp into the pinned tree. The CI cache key for
# linux/host/linux-net-next-latest does not include core/, so a cached
# tree can have stale shared-core symlinks (for example a newly added
# CCID source). apply_shared is idempotent for already-correct links.
"$REPO/gmtp/gmtp.sh" --apply --host

if [ "$BASE" = qemu-demo ]; then
	[ "$ARCH" = x86_64 ] || { echo "--base qemu-demo is x86_64 only" >&2; exit 2; }
	cp "$REPO/ci/kernel/x86_64-qemu-demo.kconfig" "$OUT/.config"
else
	"${MK[@]}" defconfig >/dev/null
fi
KCONFIG_CONFIG="$OUT/.config" "$TREE/scripts/kconfig/merge_config.sh" \
	-m -O "$OUT" "$OUT/.config" "${FRAGS[@]}" >/dev/null
"${MK[@]}" olddefconfig >/dev/null

# Every option a fragment asks for must have survived olddefconfig.
missing=0
for f in "${FRAGS[@]}"; do
	while IFS= read -r line; do
		case $line in CONFIG_*=*) ;; *) continue;; esac
		grep -qxF "$line" "$OUT/.config" || { echo "missing in .config: $line"; missing=1; }
	done < "$f"
done
[ $missing -eq 0 ] || exit 1
grep -E '^CONFIG_(GMTP|PREEMPT_RT|PREEMPT_DYNAMIC|PROVE_LOCKING|DEBUG_ATOMIC_SLEEP|KASAN)' "$OUT/.config" | tee "$OUT/gmtp-config.txt"

set +e
if [ "$TARGET" = gmtp ]; then
	{ "${MK[@]}" prepare && "${MK[@]}" net/gmtp/; } > "$OUT/build.log" 2>&1
else
	"${MK[@]}" bzImage > "$OUT/build.log" 2>&1
fi
rc=$?
set -e
grep -E 'net/gmtp/.*(warning|error):' "$OUT/build.log" | sort -u > "$OUT/gmtp-warnings.txt" || true
echo "net/gmtp warnings: $(grep -c 'warning:' "$OUT/gmtp-warnings.txt" || true), errors: $(grep -c 'error:' "$OUT/gmtp-warnings.txt" || true)"
if [ $rc -ne 0 ]; then
	grep -E 'error:|No rule to make target' "$OUT/build.log" | sort -u || true
	tail -40 "$OUT/build.log"
	echo "kernel build failed ($ARCH $TARGET)" >&2
	exit $rc
fi
[ "$TARGET" = bzImage ] && ls -l "$OUT/arch/x86/boot/bzImage"
echo "kernel build OK ($ARCH $TARGET, base $BASE)"
