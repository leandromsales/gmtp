#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# One-command entry point for the CCID comparative harness (issue #143).
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
export PATH="/sbin:/usr/sbin:/usr/local/sbin:${PATH}"
exec python3 "$ROOT/bench/ccid/run.py" "$@"
