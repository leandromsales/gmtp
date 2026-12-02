#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-only
#
# Thin wrapper kept for the documented command line. The checker is
# check_kmi_symbols.py (Python 3.8+, standard library only; no GNU-specific
# base64/grep, retries on HTTP 5xx). Usage and exit codes: see its --help.
exec python3 "$(dirname "$0")/check_kmi_symbols.py" "$@"
