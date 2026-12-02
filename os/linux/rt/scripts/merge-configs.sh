#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# Build the four validation configurations K1..K4 (docs/platforms/linux-rt.md,
# section 3) from x86_64_defconfig plus the fragments in ../configs, check that
# every option the fragments request survived `make olddefconfig`, and write
# the two diffconfig reports that must be committed with the results.
#
# Usage: merge-configs.sh KERNEL_TREE OUT_DIR
#   KERNEL_TREE  the patched net-next tree (linux/host/linux-net-next-latest);
#                it is only read, all output goes to OUT_DIR/K1..K4
#   OUT_DIR      absolute or relative path, created if missing
# Exit status: 0 all four merged and every requested option present;
#              1 a requested option is missing from a final .config.
set -euo pipefail

tree=$(cd "${1:?usage: $0 KERNEL_TREE OUT_DIR}" && pwd)
mkdir -p "${2:?usage: $0 KERNEL_TREE OUT_DIR}"
out=$(cd "$2" && pwd)
cfg=$(cd "$(dirname "$0")/../configs" && pwd)

declare -A FRAGMENTS=(
	[K1]="gmtp preempt-rt debug-locking"
	[K2]="gmtp preempt-dynamic debug-locking"
	[K3]="gmtp preempt-rt latency-tracing"
	[K4]="gmtp preempt-dynamic latency-tracing"
)

status=0
for id in K1 K2 K3 K4; do
	o="$out/$id"
	rm -rf "$o"
	mkdir -p "$o"
	files=()
	for f in ${FRAGMENTS[$id]}; do files+=("$cfg/$f.fragment"); done
	make -C "$tree" O="$o" x86_64_defconfig > "$o/defconfig.log" 2>&1
	"$tree/scripts/kconfig/merge_config.sh" -m -O "$o" "$o/.config" "${files[@]}" > "$o/merge.log" 2>&1
	make -C "$tree" O="$o" olddefconfig > "$o/olddefconfig.log" 2>&1
	for f in "${files[@]}"; do
		while IFS= read -r line; do
			case "$line" in
			CONFIG_*=*)
				grep -qxF -- "$line" "$o/.config" || { echo "$id: requested '$line' (from ${f##*/}) is not in the final .config"; status=1; }
				;;
			"# CONFIG_"*" is not set")
				sym=${line#\# }; sym=${sym%% *}
				if grep -q "^$sym=" "$o/.config"; then echo "$id: '$sym' must be unset (from ${f##*/}) but is set"; status=1; fi
				;;
			esac
		done < "$f"
	done
	echo "$id: merged, $(grep -c '^CONFIG_' "$o/.config") options set"
done
python3 "$tree/scripts/diffconfig" "$out/K2/.config" "$out/K1/.config" > "$out/diffconfig-K2-K1.txt" || true
python3 "$tree/scripts/diffconfig" "$out/K4/.config" "$out/K3/.config" > "$out/diffconfig-K4-K3.txt" || true
echo "diffconfig reports: $out/diffconfig-K2-K1.txt $out/diffconfig-K4-K3.txt"
exit $status
