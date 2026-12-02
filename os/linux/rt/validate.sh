#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# PREEMPT_RT correctness run (docs/platforms/linux-rt.md section 5, the
# reduced CI form of section 7): boots one kernel in the QEMU GStreamer
# demo topology (server, GMTP-Inter relay router, clients), runs the
# direct and relay scenarios TRIALS times each, and scans every guest's
# dmesg with scan-dmesg.sh.
#
#   os/linux/rt/validate.sh --kernel bzImage [--trials N] [--out DIR]
#                           [--cyclictest SECONDS] [--kvm]
#
# --cyclictest S  also runs a short cyclictest on the router during each
#                 trial (tooling smoke test only: latency inside TCG/CI
#                 guests is not a result, section 7.4).
# Exit 1 on any unlisted dmesg report or on a failed direct trial. Relay
# delivery is reported, not gated (known loss, PR #57 follow-ups).
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../../.." && pwd)
KERNEL=""; TRIALS=1; OUT=""; CYC=0; KVM=()
while [ $# -gt 0 ]; do
	case $1 in
	--kernel) KERNEL=$2; shift 2;;
	--trials) TRIALS=$2; shift 2;;
	--out) OUT=$2; shift 2;;
	--cyclictest) CYC=$2; shift 2;;
	--kvm) KVM=(--kvm); shift;;
	*) echo "unknown argument $1" >&2; exit 2;;
	esac
done
[ -f "$KERNEL" ] || { echo "--kernel bzImage is required" >&2; exit 2; }
OUT=${OUT:-$REPO/out/rt-validate}
mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd)
if [ "$CYC" -gt 0 ]; then
	CT=$(command -v cyclictest) || { echo "cyclictest not found (apt install rt-tests)" >&2; exit 2; }
	export ROUTER_PROBE="$CT --mlockall --priority=95 --interval=200 --distance=0 --duration=${CYC}s --histogram=1000 --quiet"
fi
rc=0; : > "$OUT/results.md"
echo "| Trial | Scenario | Demo | dmesg scan |" >> "$OUT/results.md"
echo "| --- | --- | --- | --- |" >> "$OUT/results.md"
for t in $(seq 1 "$TRIALS"); do
	for sc in "off 1" "on 2"; do
		read -r relay clients <<< "$sc"
		d="$OUT/t$t-relay-$relay-c$clients"
		allow=(); [ "$relay" = on ] && allow=(--allow-fail)
		demo=pass
		bash "$REPO/ci/interop.sh" --kernel "$KERNEL" --relay "$relay" \
			--clients "$clients" --out "$d" "${allow[@]}" "${KVM[@]}" > "$d.log" 2>&1 || { demo=FAIL; rc=1; }
		python3 -c 'import json,sys; s=json.load(open(sys.argv[1])); sys.exit(0 if s.get("ok") else 1)' \
			"$d/summary.json" 2>/dev/null || [ "$demo" = FAIL ] || demo="pass (relay loss: not all clients identical)"
		if bash "$HERE/scan-dmesg.sh" "$d"/out/*-dmesg.txt > "$d/scan.txt" 2>&1; then
			scan=clean
		else
			scan="REPORTS (see $(basename "$d")/scan.txt)"; rc=1
		fi
		echo "| $t | relay $relay, $clients client(s) | $demo | $scan |" >> "$OUT/results.md"
	done
done
cat "$OUT/results.md"
exit $rc
