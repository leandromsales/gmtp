#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# run-server.sh: serve an H.264 + AAC MPEG-TS stream over GMTP with
# gmtpserversink, in 1316-byte datagrams (7 TS packets). Run on a host whose
# kernel has CONFIG_GMTP, with GST_PLUGIN_PATH pointing at libgstgmtp.so.
#
#   CLIP=clip.ts ./run-server.sh   replay a file (make-clip.sh) in real time,
#                                  paced by its PCR (tsparse + sync=true)
#   ./run-server.sh                encode a live test clip on the fly
#
# Environment (optional): PORT=5001 FLOWNAME=1234567812345678 CLIENTS=1
#   SECONDS_=10 WIDTH=640 HEIGHT=360 FPS=30 VBITRATE=800 (kbit/s)
#   MAXRATE=0 (GMTP max TX rate in B/s, 0 = kernel default)
set -eu
PORT=${PORT:-5001}
FLOWNAME=${FLOWNAME:-1234567812345678}
CLIENTS=${CLIENTS:-1}
MAXRATE=${MAXRATE:-0}
SINK="gmtpserversink port=$PORT flowname=$FLOWNAME min-clients=$CLIENTS \
  wait-connections=true chunk-size=1316 max-tx-rate=$MAXRATE"

if [ -n "${CLIP:-}" ]; then
  # SENT_COPY=file also writes exactly what the sink was given.
  if [ -n "${SENT_COPY:-}" ]; then
    exec gst-launch-1.0 -e filesrc location="$CLIP" \
      ! tsparse set-timestamps=true alignment=7 ! tee name=t \
      ! queue ! $SINK sync=true t. ! queue ! filesink location="$SENT_COPY"
  fi
  exec gst-launch-1.0 -e filesrc location="$CLIP" \
    ! tsparse set-timestamps=true alignment=7 ! $SINK sync=true
fi

SECS=${SECONDS_:-10}
WIDTH=${WIDTH:-640}; HEIGHT=${HEIGHT:-360}; FPS=${FPS:-30}
VBITRATE=${VBITRATE:-800}
exec gst-launch-1.0 -e \
  videotestsrc is-live=true num-buffers=$((SECS * FPS)) pattern=smpte \
  ! video/x-raw,width=$WIDTH,height=$HEIGHT,framerate=$FPS/1 \
  ! clockoverlay halignment=right valignment=bottom font-desc="Sans 18" \
  ! textoverlay text="Streamed live over GMTP (IP proto ${GMTP_IPPROTO:-100}) + GStreamer" \
      valignment=top halignment=left font-desc="Sans 16" \
  ! videoconvert ! x264enc tune=zerolatency speed-preset=ultrafast \
      bitrate=$VBITRATE key-int-max=$FPS \
  ! video/x-h264,profile=constrained-baseline ! h264parse ! queue ! mux. \
  audiotestsrc is-live=true wave=sine freq=440 samplesperbuffer=1024 \
      num-buffers=$((SECS * 48000 / 1024)) \
  ! audio/x-raw,rate=48000,channels=2 ! audioconvert ! voaacenc bitrate=96000 \
  ! aacparse ! queue ! mux. \
  mpegtsmux name=mux alignment=7 ! $SINK
