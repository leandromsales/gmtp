#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Print the sizes of the Linux objects that back the opaque storage of
# hal/include/gmtp_hal.h (timer, lock, work: 128 bytes each by default,
# PR #127 / ADR-0001) for one configured kernel build directory.
#
#   os/linux/rt/hal-size-probe/run.sh KOBJ_DIR
#
# KOBJ_DIR is an O= directory of the host tree with a .config; this runs
# "make modules_prepare" there (CONFIG_MODULES=y is required), builds
# probe.ko's object and reads the sizes from its .rodata.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../../../.." && pwd)
TREE=$REPO/linux/host/linux-net-next-latest
O=$(cd "${1:?usage: $0 KOBJ_DIR}" && pwd)
grep -q '^CONFIG_MODULES=y' "$O/.config" || { echo "CONFIG_MODULES=y needed in $O/.config" >&2; exit 2; }
make -s -C "$TREE" O="$O" -j"$(nproc)" modules_prepare
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
cp "$HERE/probe.c" "$HERE/Kbuild" "$W/"
# Only probe.o is needed; modpost may fail without a full vmlinux build.
make -s -C "$O" M="$W" KBUILD_MODPOST_WARN=1 modules >"$W/build.log" 2>&1 || true
[ -f "$W/probe.o" ] || { cat "$W/build.log"; exit 1; }
grep -E '^CONFIG_(PREEMPT_RT|PROVE_LOCKING|LOCK_STAT|DEBUG_OBJECTS_TIMERS|KASAN)=' "$O/.config" | tr '\n' ' '; echo
objcopy -O binary --only-section=.rodata "$W/probe.o" "$W/rodata.bin"
python3 - "$W/rodata.bin" <<'PY'
import struct, sys
d = open(sys.argv[1], "rb").read()
i = d.find(struct.pack("<Q", 0x47485053))
names = ("timer_list spinlock_t rwlock_t work_struct delayed_work mutex "
         "hrtimer raw_spinlock_t socket_lock_t").split()
v = struct.unpack("<9Q", d[i + 8:i + 8 + 72])
for n, s in zip(names, v):
    print("%-15s %4d bytes%s" % (n, s, "  > 128" if s > 128 else ""))
PY
