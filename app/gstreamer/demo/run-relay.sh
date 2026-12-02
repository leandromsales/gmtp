#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# run-relay.sh on|off: turn the in-kernel GMTP relay (GMTP-Inter) on or off
# on an intermediate router between the server and the clients. The relay
# needs no GStreamer: it is the kernel that intercepts the client
# registrations, opens one upstream connection per flow and fans the data
# out to its clients. Builds gmtp-relay-ctl on first use.
set -eu
D=$(cd "$(dirname "$0")" && pwd)
BIN=${GMTP_RELAY_CTL:-$D/gmtp-relay-ctl}
if [ ! -x "$BIN" ]; then
  cc -O2 -Wall -static -I"$D/../../include" -o "$BIN" "$D/gmtp-relay-ctl.c"
fi
exec "$BIN" "${1:-on}"
