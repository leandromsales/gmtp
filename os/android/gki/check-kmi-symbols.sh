#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
#
# Check which symbols GMTP needs are on the Android GKI KMI symbol lists
# of one or more Android Common Kernel (ACK) branches (issue #87).
#
# Usage: os/android/gki/check-kmi-symbols.sh [branch ...]
#   default branches: android16-6.12 android17-6.18 android18-7.3
# Needs: bash, curl, base64, python3. Reads only public AOSP pages.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
symbols="$here/kmi-required-symbols.txt"
base="https://android.googlesource.com/kernel/common/+"
branches=("$@")
[ ${#branches[@]} -eq 0 ] && branches=(android16-6.12 android17-6.18 android18-7.3)
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT

for b in "${branches[@]}"; do
	mkdir -p "$work/$b"
	commit=$(curl -fsS "$base/refs/heads/$b?format=JSON" | tail -c +5 |
		python3 -c 'import json,sys; print(json.load(sys.stdin)["commit"])')
	names=$(curl -fsS "$base/$commit/gki/aarch64/symbols/?format=JSON" | tail -c +5 |
		python3 -c 'import json,sys; print(" ".join(e["name"] for e in json.load(sys.stdin)["entries"]))')
	for n in $names; do
		curl -fsS "$base/$commit/gki/aarch64/symbols/$n?format=TEXT" | base64 -d > "$work/$b/$n"
	done
	echo "# $b at $commit ($(echo "$names" | wc -w) symbol lists)"
	missing=0
	while read -r s; do
		case "$s" in ''|'#'*) continue ;; esac
		hits=$( (grep -lx "  $s" "$work/$b"/* 2>/dev/null || true) | xargs -r -n1 basename | paste -sd, -)
		if [ -z "$hits" ]; then
			echo "MISSING $s"
			missing=$((missing + 1))
		else
			echo "present $s [$hits]"
		fi
	done < "$symbols"
	echo "# $b: $missing missing"
done
