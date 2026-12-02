#!/bin/sh
# SPDX-License-Identifier: AGPL-3.0-only
# run-live-proxy.sh: GStreamer live-stream ingest proxy. Captures an external live source and
# publishes it as MPEG-TS in 1316-byte datagrams (7 x 188 B) with gmtpserversink, so a GMTP server
# can rebroadcast it and every browser/host behind a GMTP relay shares ONE upstream flow.
# Browser side: app/web/ (WASM core + WebTransport / WebRTC / WebSocket / Direct Sockets IWA).
#
#   SOURCE_KIND=synthetic ./run-live-proxy.sh                         # no network: test card + tone
#   SOURCE_KIND=hls     SOURCE_URL=https://.../live.m3u8 ./run-live-proxy.sh
#   SOURCE_KIND=youtube SOURCE_URL=https://www.youtube.com/watch?v=ID ./run-live-proxy.sh   # needs yt-dlp
#   SOURCE_KIND=rtmp    SOURCE_URL=rtmp://host/app/key ./run-live-proxy.sh
#   SOURCE_KIND=srt     SOURCE_URL=srt://host:port ./run-live-proxy.sh      # MPEG-TS over SRT
#   SOURCE_KIND=rtsp    SOURCE_URL=rtsp://host/stream ./run-live-proxy.sh   # H.264 over RTP
#   SOURCE_KIND=uri     SOURCE_URL=<any uri> ./run-live-proxy.sh            # decode + re-encode (slow, universal)
#
# Environment (optional):
#   SINK_KIND=gmtp|file|stdout|fake  (default gmtp; file needs OUT=path; stdout writes the TS to fd 1)
#   PORT=5001 FLOWNAME=1234567812345678 (16 ASCII chars) CLIENTS=1 MAXRATE=0
#   DURATION=0 (seconds, synthetic only; 0 = endless) WIDTH=640 HEIGHT=360 FPS=30 VBITRATE=800
#   RETRY=1 (restart when the source ends/fails; set 0 to run once) RETRY_DELAY=3
#   DRY_RUN=1 prints the gst-launch command and exits (used by the tests)
#
# LEGAL: only proxy streams you are authorised to redistribute. YouTube is subject to its Terms of
# Service; use your own or explicitly licensed (e.g. CC) live streams. CI uses synthetic feeds only.
set -eu

SOURCE_KIND=${SOURCE_KIND:-synthetic}
SINK_KIND=${SINK_KIND:-gmtp}
PORT=${PORT:-5001}
FLOWNAME=${FLOWNAME:-1234567812345678}
CLIENTS=${CLIENTS:-1}
MAXRATE=${MAXRATE:-0}
DURATION=${DURATION:-0}
WIDTH=${WIDTH:-640}; HEIGHT=${HEIGHT:-360}; FPS=${FPS:-30}; VBITRATE=${VBITRATE:-800}
RETRY=${RETRY:-1}; RETRY_DELAY=${RETRY_DELAY:-3}

case "$SINK_KIND" in
  gmtp)   SINK="gmtpserversink port=$PORT flowname=$FLOWNAME min-clients=$CLIENTS wait-connections=true chunk-size=1316 max-tx-rate=$MAXRATE" ;;
  file)   : "${OUT:?SINK_KIND=file needs OUT=path}"; SINK="filesink location=$OUT" ;;
  stdout) SINK="fdsink fd=1" ;;
  fake)   SINK="fakesink sync=false" ;;
  *) echo "unknown SINK_KIND=$SINK_KIND" >&2; exit 2 ;;
esac
[ "${#FLOWNAME}" -eq 16 ] || { echo "FLOWNAME must be exactly 16 characters" >&2; exit 2; }

need_url() { [ -n "${SOURCE_URL:-}" ] || { echo "SOURCE_KIND=$SOURCE_KIND needs SOURCE_URL" >&2; exit 2; }; }

pipeline() {
  case "$SOURCE_KIND" in
    synthetic)
      if [ "$DURATION" -gt 0 ]; then VB="num-buffers=$((DURATION * FPS))"; AB="num-buffers=$((DURATION * 48000 / 1024))"; else VB=""; AB=""; fi
      echo "videotestsrc is-live=true $VB pattern=smpte ! video/x-raw,width=$WIDTH,height=$HEIGHT,framerate=$FPS/1 \
! clockoverlay halignment=right valignment=bottom font-desc=\"Sans 18\" \
! textoverlay text=\"GMTP live proxy: synthetic source\" valignment=top halignment=left font-desc=\"Sans 16\" \
! videoconvert ! x264enc tune=zerolatency speed-preset=ultrafast bitrate=$VBITRATE key-int-max=$FPS \
! video/x-h264,profile=constrained-baseline ! h264parse ! queue ! mux. \
audiotestsrc is-live=true wave=sine freq=440 samplesperbuffer=1024 $AB ! audio/x-raw,rate=48000,channels=2 \
! audioconvert ! voaacenc bitrate=96000 ! aacparse ! queue ! mux. \
mpegtsmux name=mux alignment=7 ! $SINK"
      ;;
    hls|youtube)
      need_url
      url=$SOURCE_URL
      if [ "$SOURCE_KIND" = youtube ]; then
        command -v yt-dlp >/dev/null 2>&1 || { echo "yt-dlp is required for SOURCE_KIND=youtube" >&2; exit 3; }
        if [ "${DRY_RUN:-0}" = 1 ]; then url="<resolved-by-yt-dlp>"; else
          # Re-resolved on every (re)start because the media URL expires.
          url=$(yt-dlp -g -f "${YT_FORMAT:-best[protocol^=m3u8]/best}" "$SOURCE_URL" | head -n1)
        fi
      fi
      # hlsdemux passes the MPEG-TS segments through unchanged (no re-encode); fMP4 playlists need SOURCE_KIND=uri.
      echo "souphttpsrc location=\"$url\" is-live=true ! hlsdemux ! tsparse set-timestamps=true alignment=7 ! $SINK"
      ;;
    rtmp)
      need_url
      echo "rtmpsrc location=\"$SOURCE_URL\" ! flvdemux name=d d.video ! queue ! h264parse config-interval=-1 ! mux. \
d.audio ! queue ! aacparse ! mux. mpegtsmux name=mux alignment=7 ! $SINK"
      ;;
    srt)
      need_url
      echo "srtsrc uri=\"$SOURCE_URL\" ! tsparse set-timestamps=true alignment=7 ! $SINK"
      ;;
    rtsp)
      need_url
      echo "rtspsrc location=\"$SOURCE_URL\" latency=200 ! rtph264depay ! h264parse config-interval=-1 ! queue ! mpegtsmux alignment=7 ! $SINK"
      ;;
    uri)
      need_url
      echo "uridecodebin uri=\"$SOURCE_URL\" name=d d. ! queue ! videoconvert ! videoscale ! video/x-raw,width=$WIDTH,height=$HEIGHT \
! x264enc tune=zerolatency speed-preset=ultrafast bitrate=$VBITRATE key-int-max=$FPS ! h264parse ! queue ! mux. \
d. ! queue ! audioconvert ! audioresample ! voaacenc bitrate=96000 ! aacparse ! queue ! mux. \
mpegtsmux name=mux alignment=7 ! $SINK"
      ;;
    *) echo "unknown SOURCE_KIND=$SOURCE_KIND" >&2; exit 2 ;;
  esac
}

if [ "${DRY_RUN:-0}" = 1 ]; then
  PIPE=$(pipeline) || exit $?
  echo "gst-launch-1.0 -e $PIPE"
  exit 0
fi

while :; do
  # pipeline() runs again on every iteration, so expiring YouTube URLs are re-resolved each time.
  PIPE=$(pipeline) || exit $?
  eval "gst-launch-1.0 -e $PIPE" && rc=0 || rc=$?
  [ "$RETRY" = 1 ] || exit "$rc"
  # A finite synthetic run (DURATION>0) is a one-shot test feed, never restarted.
  if [ "$SOURCE_KIND" = synthetic ] && [ "$DURATION" -gt 0 ]; then exit "$rc"; fi
  echo "source ended (rc=$rc); restarting in ${RETRY_DELAY}s" >&2
  sleep "$RETRY_DELAY"
done
