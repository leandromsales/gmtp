#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# run-client.sh <server-ip> <out.ts>: receive the GMTP stream with
# gmtpclientsrc and write the MPEG-TS to a file. Set DECODE=1 to decode
# and count frames instead of only saving (needs tsdemux/avdec_h264).
set -eu
HOST=${1:?server address}
OUT=${2:-received.ts}
PORT=${PORT:-5001}
FLOWNAME=${FLOWNAME:-1234567812345678}
IDLE=${IDLE:-5}

CAPS="video/mpegts,systemstream=(boolean)true,packetsize=(int)188"
if [ "${DECODE:-0}" = 1 ]; then
  exec gst-launch-1.0 -e gmtpclientsrc host=$HOST port=$PORT \
    flowname=$FLOWNAME idle-timeout=$IDLE caps="$CAPS" \
    ! tee name=t ! queue ! filesink location="$OUT" \
    t. ! queue ! tsdemux ! h264parse ! avdec_h264 ! fakesink sync=false
fi
exec gst-launch-1.0 -e gmtpclientsrc host=$HOST port=$PORT \
  flowname=$FLOWNAME idle-timeout=$IDLE caps="$CAPS" \
  ! filesink location="$OUT"
