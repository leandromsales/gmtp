#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# Regenerate the autotools files, then run ./configure with any arguments.
set -e
cd "$(dirname "$0")"
autoreconf --force --install
./configure "$@"
