#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Drive one CCID matrix cell in the pinned NS-3 / DCE tree, if present.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
DCE="$ROOT/linux/ns3/linux-net-next-nuse-latest/tools/testing/libos/buildtop/source/ns-3-dce"
CELL=${1:-}
if [ -z "$CELL" ]; then
	echo "usage: $0 <cell-id> [dce-arguments...]" >&2
	exit 2
fi
if [ ! -x "$DCE/waf" ]; then
	echo "NS-3/DCE tree is not provisioned at:" >&2
	echo "  $DCE" >&2
	echo "See bench/ccid/NS3.md (checkout-trees.sh + the modernization guide)." >&2
	exit 2
fi
# Map a few well-known cells onto in-tree DCE programmes; the rest are
# expected to be added as the NUSE kernel gains CCIDs 1–4.
case "$CELL" in
A1) PROG=dce-gmtp-a1 ;;
A2) PROG=dce-gmtp-a2 ;;
B1) PROG=dce-gmtp-b1 ;;
*)
	echo "no DCE programme is wired for cell $CELL yet (see bench/ccid/NS3.md)" >&2
	exit 2
	;;
esac
cd "$DCE"
shift
exec ./waf --run "$PROG $*"
