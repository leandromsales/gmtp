#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# QEMU interop run for CI (#68): boots the GMTP kernel in the GStreamer demo
# topology (app/gstreamer/demo/run-qemu-demo.sh), then writes a Markdown
# summary of app/gstreamer/demo/verify-demo.py's summary.json.
#
#   ci/interop.sh --kernel bzImage [--relay on|off] [--clients N]
#                 [--seconds N] [--netem PROFILE] [--out DIR]
#                 [--summary FILE] [--allow-fail] [--kvm]
#
# --netem PROFILE   a profile of ci/netem-profiles.env (clean, backbone,
#                   access, lossy)
# --summary FILE    append the Markdown table there ($GITHUB_STEP_SUMMARY)
# --allow-fail      exit 0 even if a client did not get a decodable stream
#                   (relay runs: known loss, see the PR #57 follow-ups);
#                   GMTP packets on the expected IP protocol are still
#                   required.
# --kvm             use KVM instead of TCG (GitHub Linux runners allow it
#                   once the runner user may open /dev/kvm)
# GMTP_IPPROTO=254 runs against a CONFIG_GMTP_IPPROTO_EXPERIMENTAL kernel.
set -euo pipefail
REPO=$(cd "$(dirname "$0")/.." && pwd)
KERNEL=""; RELAY=off; CLIENTS=1; SECS=10; NETEM=clean; OUT=""; SUMMARY=""
ALLOW_FAIL=0; KVM=()
while [ $# -gt 0 ]; do
	case $1 in
	--kernel) KERNEL=$2; shift 2;;
	--relay) RELAY=$2; shift 2;;
	--clients) CLIENTS=$2; shift 2;;
	--seconds) SECS=$2; shift 2;;
	--netem) NETEM=$2; shift 2;;
	--out) OUT=$2; shift 2;;
	--summary) SUMMARY=$2; shift 2;;
	--allow-fail) ALLOW_FAIL=1; shift;;
	--kvm) KVM=(--kvm); shift;;
	*) echo "unknown argument $1" >&2; exit 2;;
	esac
done
[ -f "$KERNEL" ] || { echo "--kernel bzImage is required" >&2; exit 2; }
# shellcheck source=ci/netem-profiles.env
. "$REPO/ci/netem-profiles.env"
a="NETEM_${NETEM}_A"; b="NETEM_${NETEM}_B"
[ -n "${!a+x}" ] || { echo "unknown netem profile $NETEM" >&2; exit 2; }
export NETEM_A="${!a}" NETEM_B="${!b}"
export GMTP_IPPROTO=${GMTP_IPPROTO:-100}
OUT=${OUT:-$REPO/out/interop/relay-$RELAY-c$CLIENTS-$NETEM-p$GMTP_IPPROTO}
rm -rf "$OUT"; mkdir -p "$OUT"

rc=0
"$REPO/app/gstreamer/demo/run-qemu-demo.sh" --kernel "$KERNEL" \
	--relay "$RELAY" --clients "$CLIENTS" --seconds "$SECS" --out "$OUT" "${KVM[@]}" || rc=$?

python3 - "$OUT" "$RELAY" "$CLIENTS" "$NETEM" "$GMTP_IPPROTO" "$rc" \
	> "$OUT/summary.md" <<'PY'
import json, os, sys
out, relay, clients, netem, proto, rc = sys.argv[1:]
path = os.path.join(out, "summary.json")
s = json.load(open(path)) if os.path.exists(path) else {}
print("### GMTP interop: relay %s, %s client(s), netem %s, IP protocol %s"
      % (relay, clients, netem, proto))
print()
print("Guest kernel `%s`, demo exit %s." % (s.get("guest_kernel", "?"), rc))
print()
print("| Node | GMTP datagrams | Bytes | Identical to sent | Decode errors | OK |")
print("| --- | ---: | ---: | :---: | ---: | :---: |")
srv = s.get("server", {})
print("| server (sent) | %s | %s | | | |" % (srv.get("datagrams", "?"), srv.get("bytes", "?")))
for name, c in sorted(s.get("clients", {}).items()):
    g = c.get("gst", {})
    print("| %s | %s | %s | %s | %s | %s |" % (
        name, g.get("datagrams", "?"), g.get("bytes", "?"),
        "yes" if c.get("identical_to_sent") else "no",
        c.get("decode_errors", "?"), "yes" if c.get("ok") else "no"))
print()
for seg, p in sorted(s.get("pcap", {}).items()):
    types = ", ".join("%s %d" % kv for kv in sorted(p.get("by_type", {}).items()))
    print("- `%s`: %d packets on IP protocol %s (%s)" % (seg, p.get("packets", 0), proto, types))
PY
cat "$OUT/summary.md"
[ -n "$SUMMARY" ] && cat "$OUT/summary.md" >> "$SUMMARY"

# GMTP must be on the wire with the expected protocol number.
# A missing summary.json means the demo never got as far as verify-demo.py
# (encode, boot, or tooling failure): that is not the known relay-loss case,
# so --allow-fail does not apply.
if [ ! -f "$OUT/summary.json" ]; then
	echo "interop: $OUT/summary.json was not written (demo exit $rc)" >&2
	exit 1
fi
python3 - "$OUT/summary.json" <<'PY' || exit 1
import json, sys
s = json.load(open(sys.argv[1]))
n = sum(p.get("packets", 0) for p in s.get("pcap", {}).values())
if n == 0:
    sys.exit("no GMTP packets on the expected IP protocol in the pcaps")
PY
if [ "$rc" -ne 0 ] && [ "$ALLOW_FAIL" = 1 ]; then
	echo "interop: clients failed (allowed for this run)"
	rc=0
fi
exit "$rc"
