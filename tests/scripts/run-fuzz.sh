#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Run the libFuzzer target for the GMTP header parser with ASan and UBSan.
#   scripts/run-fuzz.sh [SECONDS]   (default 600: the per-PR budget of #67)
# The seed corpus is built from the golden vectors; new corpus entries and
# crash reproducers go to $OUT (kept by CI as artifacts on failure).
set -euo pipefail
HERE=$(cd "$(dirname "$0")/.." && pwd)
OUT=${OUT:-$HERE/../out/tests-fuzz}
SECS=${1:-600}
mkdir -p "$OUT/corpus" "$OUT/artifacts"
CC=${CC:-clang}
ROOT=$(cd "$HERE/.." && pwd)
inc=(-I"$HERE/support" -I"$ROOT/core/include" -I"$ROOT/hal/include" -I"$ROOT/transport/udp")
"$CC" -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all \
	"${inc[@]}" "$HERE/fuzz/fuzz_wire.c" "$ROOT/core/wire/wire.c" \
	-o "$OUT/fuzz_wire"
"$CC" -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all \
	"${inc[@]}" "$HERE/fuzz/fuzz_udp.c" "$ROOT/core/wire/wire.c" \
	"$ROOT/core/util/hash.c" "$ROOT/core/util/addr.c" \
	"$ROOT/core/cc/cc_wire.c" "$ROOT/transport/udp/gmtp_udp.c" \
	-o "$OUT/fuzz_udp"
for v in "$HERE"/vectors/*.hex; do
	python3 -c 'import sys; sys.stdout.buffer.write(bytes.fromhex(
	    [l[6:].strip() for l in open(sys.argv[1]) if l.startswith("gmtp: ")][0]))' \
		"$v" > "$OUT/corpus/$(basename "$v" .hex).bin"
done
"$OUT/fuzz_wire" -max_total_time="$SECS" -print_final_stats=1 \
	-artifact_prefix="$OUT/artifacts/wire-" "$OUT/corpus"
UDP_SECS=$SECS
if [ "$UDP_SECS" -gt 30 ]; then UDP_SECS=30; fi
mkdir -p "$OUT/corpus-udp"
# Seed with the shim+payload of the first golden vector if xxd exists; otherwise
# the empty corpus is fine — libFuzzer starts from the wire corpus too.
cp "$OUT/corpus/"* "$OUT/corpus-udp/" 2>/dev/null || true
"$OUT/fuzz_udp" -max_total_time="$UDP_SECS" -print_final_stats=1 \
	-artifact_prefix="$OUT/artifacts/udp-" "$OUT/corpus-udp"
