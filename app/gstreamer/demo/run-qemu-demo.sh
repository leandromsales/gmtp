#!/bin/bash
# SPDX-License-Identifier: AGPL-3.0-only
# run-qemu-demo.sh [--relay on|off] [--clients 1|2] [--seconds N]
#                  [--kernel bzImage] [--out DIR]
#
# End-to-end GStreamer-over-GMTP demo on one Linux host, no cloud:
#
#   server 10.10.1.2 --- router 10.10.1.1|10.10.2.1 --- c1 10.10.2.11
#                                                    \-- c2 10.10.2.12
#
# Every node is a QEMU/KVM guest that boots a kernel with CONFIG_GMTP and
# a busybox initramfs, then runs the host's own GStreamer (exported
# read-only over 9p) under chroot. The server replays a test clip in real time
# (H.264 + AAC, MPEG-TS, 1316-byte GMTP datagrams) into gmtpserversink;
# every client receives it with gmtpclientsrc and writes it to a file. With
# --relay on the router runs GMTP-Inter, the in-kernel relay; with --relay
# off it only forwards IP. Guest links are QEMU socket multicast hubs, so
# no host bridge or tap is needed. QEMU dumps both segments to pcap so the
# GMTP traffic (IP protocol 100, or 254 with GMTP_IPPROTO=254 and a
# CONFIG_GMTP_IPPROTO_EXPERIMENTAL kernel) can be counted outside the guests.
#
# NETEM_A / NETEM_B (netem arguments, e.g. "delay 5ms rate 100mbit") shape
# the router's server-side (eth0) and client-side (eth1) links with tc
# netem; see ci/netem-profiles.env. Empty (default) leaves the links as is.
# ROUTER_PROBE runs a command on the router during the stream (output in
# out/router-probe.txt), e.g. cyclictest for os/linux/rt/validate.sh.
#
# Guests use TCG (software emulation) by default; --kvm uses KVM, which
# needs working (nested) virtualization on the host.
#
# Needs: qemu-system-x86, gstreamer1.0 tools + plugins (good,
# bad, ugly, libav), ffmpeg/ffprobe, busybox (static), cpio, a built
# app/gstreamer/gst-plugin-gmtp, and sudo for KVM and for exporting /.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../../.." && pwd)
PLUGIN_DIR=$REPO/app/gstreamer/gst-plugin-gmtp/src/.libs
RELAY=off; CLIENTS=1; SECS=10; KERNEL=${GMTP_BZIMAGE:-}; OUT=""; ACCEL=tcg
MEM=${GUEST_MEM:-768}
STAGGER=${CLIENT_STAGGER:-0}   # extra seconds between client starts
while [ $# -gt 0 ]; do
  case $1 in
    --relay) RELAY=$2; shift 2;;
    --clients) CLIENTS=$2; shift 2;;
    --seconds) SECS=$2; shift 2;;
    --kernel) KERNEL=$2; shift 2;;
    --out) OUT=$2; shift 2;;
    --kvm) ACCEL=kvm; shift;;
    *) echo "unknown argument $1" >&2; exit 2;;
  esac
done
[ -n "$KERNEL" ] && [ -f "$KERNEL" ] || {
  echo "give a GMTP bzImage with --kernel or GMTP_BZIMAGE" >&2; exit 2; }
[ -f "$PLUGIN_DIR/libgstgmtp.so" ] || {
  echo "build the plugin first: (cd $REPO/app/gstreamer/gst-plugin-gmtp && ./autogen.sh && make)" >&2; exit 2; }
OUT=${OUT:-$HERE/runs/$(date +%Y%m%d-%H%M%S)-relay-$RELAY-c$CLIENTS}
mkdir -p "$OUT/out"; OUT=$(cd "$OUT" && pwd)
log() { echo "$(date '+%F %T') $*" | tee -a "$OUT/demo.log"; }

# The clip is encoded once on the host; the server replays it in real time.
log "encoding a ${SECS}s test clip"
sh "$HERE/make-clip.sh" "$OUT/clip.ts" "$SECS"

# Static helper and initramfs
# GMTP_IPPROTO=254 runs the demo on a CONFIG_GMTP_IPPROTO_EXPERIMENTAL
# kernel (#59); the default is the IANA number 100.
GMTP_IPPROTO=${GMTP_IPPROTO:-100}
export GMTP_IPPROTO
COMPAT=""; [ "$GMTP_IPPROTO" = 254 ] && COMPAT=-DGMTP_IPPROTO_COMPAT_254
cc -O2 -Wall -static $COMPAT -I"$REPO/app/include" -o "$OUT/gmtp-relay-ctl" \
  "$HERE/gmtp-relay-ctl.c"
IR=$(mktemp -d)
mkdir -p "$IR"/{bin,proc,sys,dev,tmp}
cp "$(command -v busybox)" "$IR/bin/busybox"
cp "$HERE/guest-init" "$IR/init"; chmod +x "$IR/init"
(cd "$IR" && find . | cpio -o -H newc 2>/dev/null | gzip -1) > "$OUT/initramfs.cpio.gz"
rm -rf "$IR"

# Per-role scripts (run inside the chroot, so host paths work as-is)
ENV="export GMTP_IPPROTO=$GMTP_IPPROTO HOME=/tmp GST_REGISTRY=/tmp/gst-registry.bin GST_PLUGIN_PATH=$PLUGIN_DIR GST_DEBUG=gmtp*:4,GST_ELEMENT_FACTORY:1 GST_DEBUG_NO_COLOR=1"
# Behind a relay the server sees one upstream connection for all clients.
SRV_CLIENTS=$CLIENTS; [ "$RELAY" = on ] && SRV_CLIENTS=1
cat > "$OUT/guest-server.sh" <<EOS
$ENV
cd $OUT/out
SENT_COPY=$OUT/out/server-sent.ts CLIP=$OUT/clip.ts CLIENTS=$SRV_CLIENTS sh $HERE/run-server.sh > server-gst.txt 2>&1
rc=\$?; touch server.done; exit \$rc
EOS
NETEM_A=${NETEM_A:-}; NETEM_B=${NETEM_B:-}; ROUTER_PROBE=${ROUTER_PROBE:-}
cat > "$OUT/guest-router.sh" <<EOS
# Optional link impairment (needs CONFIG_NET_SCH_NETEM and the host's tc).
PATH=/usr/sbin:/sbin:\$PATH
[ -n "$NETEM_A" ] && tc qdisc replace dev eth0 root netem $NETEM_A
[ -n "$NETEM_B" ] && tc qdisc replace dev eth1 root netem $NETEM_B
tc qdisc show > $OUT/out/router-qdisc.txt 2>&1
# Optional measurement on the router while the stream runs (ROUTER_PROBE,
# e.g. a cyclictest command line, os/linux/rt/validate.sh).
[ -n "$ROUTER_PROBE" ] && ( $ROUTER_PROBE > $OUT/out/router-probe.txt 2>&1 & )
# Wait until the server and every client are done (or 180 s).
for i in \$(seq 900); do
  n=\$(ls $OUT/out/*.done 2>/dev/null | wc -l)
  [ \$n -ge $((CLIENTS + 1)) ] && break; sleep 0.2
done
exit 0
EOS
for i in $(seq 1 "$CLIENTS"); do
cat > "$OUT/guest-c$i.sh" <<EOS
$ENV
cd $OUT/out
sleep $((2 + (i - 1) * STAGGER))
sh $HERE/run-client.sh 10.10.1.2 $OUT/out/c$i-received.ts > c$i-gst.txt 2>&1
rc=\$?; touch c$i.done; exit \$rc
EOS
done

# Guests. Segment A: server + router eth0. Segment B: router eth1 + clients.
SEGA=230.0.0.1:$((20000 + RANDOM % 10000)); SEGB=230.0.0.2:$((30000 + RANDOM % 10000))
boot() { # boot <role> <mac-suffix> <netdev args...>
  local role=$1 mac=$2; shift 2
  local acc="-accel tcg,thread=multi -cpu max"
  [ "$ACCEL" = kvm ] && acc="-enable-kvm -cpu host"
  sudo qemu-system-x86_64 $acc -smp 2 -m "$MEM" \
    -kernel "$KERNEL" -initrd "$OUT/initramfs.cpio.gz" \
    -append "console=ttyS0 loglevel=4 log_buf_len=16M panic=5 gmtpdemo.role=$role gmtpdemo.share=$OUT gmtpdemo.relay=$RELAY" \
    -fsdev local,id=hr,path=/,security_model=none,readonly=on \
    -device virtio-9p-pci,fsdev=hr,mount_tag=hostroot \
    -fsdev local,id=sh,path="$OUT",security_model=none \
    -device virtio-9p-pci,fsdev=sh,mount_tag=shared \
    "$@" -serial file:"$OUT/console-$role.log" -monitor none -display none \
    -no-reboot > "$OUT/qemu-$role.txt" 2>&1 &
  PIDS+=($!)
}
nic() { # nic <id> <segment> <mac> [pcap]
  local a="-netdev socket,id=$1,mcast=$2,localaddr=127.0.0.1 -device virtio-net-pci,netdev=$1,mac=$3"
  [ -n "${4:-}" ] && a="$a -object filter-dump,id=d$1,netdev=$1,file=$4"
  echo $a
}
PIDS=()
log "kernel $(file -b "$KERNEL" | sed 's/.*version \([^ ]*\).*/\1/') relay=$RELAY clients=$CLIENTS seconds=$SECS netem_a='$NETEM_A' netem_b='$NETEM_B' out=$OUT"
boot server 1 $(nic n0 $SEGA 52:54:00:00:01:00 "$OUT/segA-server.pcap")
boot router 2 $(nic n0 $SEGA 52:54:00:00:02:00) \
  $(nic n1 $SEGB 52:54:00:00:02:01 "$OUT/segB-router.pcap")
for i in $(seq 1 "$CLIENTS"); do
  boot c$i 3 $(nic n0 $SEGB 52:54:00:00:0$((2 + i)):00)
done
T0=$(date +%s)
for p in "${PIDS[@]}"; do
  while ps -p "$p" >/dev/null 2>&1; do
    [ $(( $(date +%s) - T0 )) -gt ${DEMO_TIMEOUT:-600} ] && { log "timeout, killing guests"; sudo pkill -f "gmtpdemo.share=$OUT" || true; break; }
    sleep 1
  done
done
sudo chown -R "$(id -u):$(id -g)" "$OUT"
log "guests finished after $(( $(date +%s) - T0 )) s"
for f in "$OUT"/out/*.rc; do log "$(basename "$f" .rc) exit $(cat "$f")"; done
python3 "$HERE/verify-demo.py" "$OUT" | tee -a "$OUT/demo.log"
