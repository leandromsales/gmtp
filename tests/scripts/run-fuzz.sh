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
"$CC" -g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all \
	-I"$HERE/support" "$HERE/fuzz/fuzz_wire.c" "$HERE/support/gmtp_wire.c" \
	-o "$OUT/fuzz_wire"
for v in "$HERE"/vectors/*.hex; do
	python3 -c 'import sys; sys.stdout.buffer.write(bytes.fromhex(
	    [l[6:].strip() for l in open(sys.argv[1]) if l.startswith("gmtp: ")][0]))' \
		"$v" > "$OUT/corpus/$(basename "$v" .hex).bin"
done
"$OUT/fuzz_wire" -max_total_time="$SECS" -print_final_stats=1 \
	-artifact_prefix="$OUT/artifacts/" "$OUT/corpus"
