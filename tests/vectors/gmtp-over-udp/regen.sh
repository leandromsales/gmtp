#!/bin/sh
# Regenerate vectors.json from the real GMTP uapi header and check it.
# Usage: [CC=gcc|clang] tests/vectors/gmtp-over-udp/regen.sh [--check]   (run from anywhere)
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
uapi="$root/linux/patches/host-linux-net-next-latest/include/uapi"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/inc/linux"
cp "$uapi/linux/gmtp.h" "$tmp/inc/linux/gmtp.h"
${CC:-cc} -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror \
    -I"$here/shim" -I"$tmp/inc" -o "$tmp/gen" "$here/gen_vectors.c"
"$tmp/gen" > "$tmp/vectors.json"
python3 "$here/check_vectors.py" "$tmp/vectors.json"
if [ "${1:-}" = "--check" ]; then
    cmp "$tmp/vectors.json" "$here/vectors.json"
    echo "vectors.json is up to date"
else
    cp "$tmp/vectors.json" "$here/vectors.json"
    echo "wrote $here/vectors.json"
fi
