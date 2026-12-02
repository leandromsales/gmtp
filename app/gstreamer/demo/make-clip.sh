#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# make-clip.sh <out.ts> [seconds]: encode the demo test clip (SMPTE bars,
# clock and caption, 440 Hz tone) as H.264 constrained baseline + AAC in
# MPEG-TS, 1316-byte aligned. Same encoder settings as the live mode of
# run-server.sh. WIDTH, HEIGHT, FPS and VBITRATE (kbit/s) can be set.
set -eu
OUT=${1:?out.ts}
SECS=${2:-10}
WIDTH=${WIDTH:-640}; HEIGHT=${HEIGHT:-360}; FPS=${FPS:-30}
VBITRATE=${VBITRATE:-800}
exec gst-launch-1.0 -q -e \
  videotestsrc num-buffers=$((SECS * FPS)) pattern=smpte \
  ! video/x-raw,width=$WIDTH,height=$HEIGHT,framerate=$FPS/1 \
  ! timeoverlay halignment=right valignment=bottom font-desc="Sans 18" \
  ! textoverlay text="Streamed live over GMTP (IP proto ${GMTP_IPPROTO:-100}) + GStreamer" \
      valignment=top halignment=left font-desc="Sans 16" \
  ! videoconvert ! x264enc tune=zerolatency speed-preset=ultrafast \
      bitrate=$VBITRATE key-int-max=$FPS \
  ! video/x-h264,profile=constrained-baseline ! h264parse ! queue ! mux. \
  audiotestsrc wave=sine freq=440 samplesperbuffer=1024 \
      num-buffers=$((SECS * 48000 / 1024)) \
  ! audio/x-raw,rate=48000,channels=2 ! audioconvert ! voaacenc bitrate=96000 \
  ! aacparse ! queue ! mux. \
  mpegtsmux name=mux alignment=7 ! filesink location="$OUT"
