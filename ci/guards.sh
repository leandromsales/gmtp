#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Source guards for CI (#68). Each check runs only if its files exist, so
# the same script works before and after PR #125 (GMTP-over-UDP vectors)
# and PR #127 (HAL contract) are merged.
set -uo pipefail
REPO=$(cd "$(dirname "$0")/.." && pwd)
cd "$REPO" || exit 2
rc=0
step() { echo "::group::$1"; shift; if "$@"; then echo "ok"; else echo "FAILED: $*"; rc=1; fi; echo "::endgroup::"; }
skip() { echo "skip: $1 (not on this branch yet)"; }

step "IP protocol 100 audit (#59)" bash ci/check-ipproto.sh
# shellcheck disable=SC2016 # expanded by the inner bash
step "shellcheck ci/ and tests/" bash -c 'shellcheck -x ci/*.sh tests/scripts/*.sh bench/ccid/run.sh bench/ccid/ns3/run-cell.sh $(ls os/linux/rt/*.sh 2>/dev/null)'
step "shellcheck app scripts (errors only)" bash -c 'shellcheck -S error app/gstreamer/demo/*.sh app/gstreamer/demo/guest-init'
step "python syntax" bash -c 'python3 -m py_compile tests/tools/*.py app/gstreamer/demo/verify-demo.py bench/ccid/run.py bench/ccid/analyze.py'  # app/python/gmtp.py is Python 2
if command -v actionlint >/dev/null; then
	step "actionlint" actionlint
else
	skip "actionlint (not installed)"
fi
if [ -x tests/vectors/gmtp-over-udp/regen.sh ] || [ -f tests/vectors/gmtp-over-udp/regen.sh ]; then
	step "GMTP-over-UDP vectors up to date (#62)" sh tests/vectors/gmtp-over-udp/regen.sh --check
else
	skip "tests/vectors/gmtp-over-udp/regen.sh (PR #125)"
fi
if [ -f tests/ci/check-core-hygiene.sh ]; then
	step "core hygiene (ADR-0001, #60)" sh tests/ci/check-core-hygiene.sh "$REPO"
else
	skip "tests/ci/check-core-hygiene.sh (PR #127)"
fi
exit $rc
