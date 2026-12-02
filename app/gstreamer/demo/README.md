# GStreamer over GMTP: demo

A live H.264 + AAC stream sent with `gmtpserversink` and received with
`gmtpclientsrc` over real GMTP sockets (`IPPROTO_GMTP` 254, `SOL_GMTP`
300), on a Linux kernel built with GMTP, with or without a GMTP relay in
the path. Everything runs on one Linux machine in QEMU. No cloud resources.

License: AGPL-3.0-only (`COPYING.AGPL-3.0` at the repository root).

## Files

| File | What it does |
| --- | --- |
| `make-clip.sh <out.ts> [s]` | Encodes the test clip: SMPTE bars, running time and caption, 640x360 at 30 fps, H.264 constrained baseline at 800 kbit/s, 440 Hz AAC at 96 kbit/s, MPEG-TS aligned to 1316 bytes. |
| `run-server.sh` | Serves the stream with `gmtpserversink` in 1316-byte datagrams. `CLIP=file.ts` replays a file in real time (paced by its PCR); without `CLIP` it encodes the same clip live. |
| `run-client.sh <server> <out.ts>` | Receives with `gmtpclientsrc` and writes the MPEG-TS to a file. `DECODE=1` also decodes it. |
| `run-relay.sh on\|off` | Turns GMTP-Inter, the in-kernel relay, on or off on a router. Builds `gmtp-relay-ctl` from `gmtp-relay-ctl.c` on first use. |
| `run-qemu-demo.sh` | Boots server, router and clients as QEMU guests on a GMTP kernel, runs the three scripts above, and checks the result. |
| `guest-init` | PID 1 of the guests. |
| `verify-demo.py <run>` | Counts GMTP packets in the pcaps, compares bytes and checksums, and runs `ffprobe`/`ffmpeg` on every received file. Writes `summary.json`. |

## On two GMTP hosts

```sh
# both hosts
(cd ../gst-plugin-gmtp && ./autogen.sh && make)
export GST_PLUGIN_PATH=$PWD/../gst-plugin-gmtp/src/.libs

# server (10.10.1.2)
./make-clip.sh clip.ts 10
CLIP=clip.ts ./run-server.sh          # or ./run-server.sh for a live encode

# client
./run-client.sh 10.10.1.2 received.ts
ffprobe received.ts

# optional router between them, with the relay
./run-relay.sh on
```

Set `CLIENTS=n` on the server to wait for n connections before it starts.
Behind a relay the server sees one connection (the relay's), whatever the
number of clients.

## In QEMU on one machine

```sh
sudo apt install qemu-system-x86 busybox-static cpio ffmpeg \
  gstreamer1.0-tools gstreamer1.0-plugins-base gstreamer1.0-plugins-good \
  gstreamer1.0-plugins-bad gstreamer1.0-plugins-ugly gstreamer1.0-libav
./run-qemu-demo.sh --kernel /path/to/bzImage --relay off --clients 1
./run-qemu-demo.sh --kernel /path/to/bzImage --relay on --clients 2
```

`--kernel` is a `bzImage` from `linux/host/linux-net-next-latest` with GMTP,
virtio-net and 9p built in (the W-VM kernels). Topology:

```text
server 10.10.1.2 ---- 10.10.1.1 router 10.10.2.1 ---- c1 10.10.2.11
                                                 \--- c2 10.10.2.12
```

The guests boot a busybox initramfs, mount the host's root filesystem
read-only over 9p and run the host's `gst-launch-1.0` and the plugin under
`chroot`, so nothing has to be installed in the guests. Links are QEMU
socket multicast hubs (no host bridge, tap or iptables change). QEMU writes
both segments to `segA-server.pcap` and `segB-router.pcap`.

Guests use TCG by default. `--kvm` uses KVM where nested virtualization
works. `CLIENT_STAGGER=s` starts each client s seconds after the previous
one. Results go to `runs/<date>-relay-<on|off>-c<n>/` (gitignored); exit
status 0 means every client file decoded without errors.

## Results (2 December 2026)

Kernel: `main` at `ffae2954` (PR #55 merged), Linux 7.3.0-rc5 with KASAN,
QEMU 10.0.13 TCG, 2 vCPUs and 768 MB per guest. Clip: 10 s.

### Without relay (`--relay off --clients 1`)

The router only forwards IP. Two runs, both clean.

| Measure | Run 1 | Run 2 |
| --- | --- | --- |
| Datagrams sent by `gmtpserversink` | 983 | 984 |
| GMTP DATA packets on both segments | 983 | 984 |
| Payload on the wire (IP length - 20 - 40) | 1,293,440 B | 1,293,816 B |
| Datagrams / bytes received by `gmtpclientsrc` | 983 / 1,293,440 B | 984 / 1,293,816 B |
| Received file identical (MD5) to what the sink was given | yes | yes |
| `ffprobe` | MPEG-TS, 10.0 s, H.264 Constrained Baseline 640x360 yuv420p 30 fps, 300 frames; AAC LC 48 kHz stereo, 468 frames | same |
| `ffmpeg` decode errors | 0 | 0 |
| Control packets (segment A) | REGISTER 1, REGISTER_REPLY 1, ROUTE_NOTIFY 1, ACK 950, CLOSE 2, RESET 1 | ACK 947, others the same |

Every datagram carried 1316 bytes of payload in a 1376-byte IP packet.
The server's kernel log shows the handshake: `LISTEN | Packet: REGISTER`,
`MSS: 1444`, `REQUEST/REGISTER_RECEIVED --> OPEN`, `Start sending data
packets...`, then `OPEN --> ACTIVE_CLOSEREQ --> CLOSED`. No KASAN report
was raised by GMTP code.

### With the relay (`--relay on`)

The relay terminates the server connection and sends one copy of each
packet to the multicast channel `239.192.0.0` for all its clients.

| Run | Server → relay DATA | Relay → 239.192.0.0 DATA | Received per client | Decode |
| --- | --- | --- | --- | --- |
| 1 client | 983 | 665 (68%) | c1 665 | 195 of 300 video frames, errors |
| 2 clients, together | 982 | 637 (65%) | c1 637, c2 637 (identical files) | 175 frames each, errors |
| 2 clients, 4 s apart | 984 | 709 (72%) | c1 709, c2 526 (c2 joined late) | 165 / 142 frames, errors |
| 2 clients, together (second try) | 28, then the relay closed the upstream connection | 13 | 13 each | failed |

The relay data path works: one upstream connection, one multicast copy for
any number of clients, and every client gets every packet the relay sends.
But the relay forwards only 65 to 72 percent of what it receives, and the
upstream registration can fail when two clients join at the same moment.
The relay's kernel log shows `gmtp_inter_feedback_rcv: Reporter is NULL!`
for each client FEEDBACK (no reporter is elected), repeated
`Waiting RegisterReply` / `gmtp_inter_close_rcv` in the failed try, and a
`WARNING` in `nf_hook_slow` (a hook returned an unknown verdict) when the
relay handles the server's CLOSE. These are kernel issues for follow-up,
not plugin issues. Part of the loss may also come from running the relay
under TCG with KASAN; it has to be measured again with KVM.

## Caveats

1. The QEMU host here had no usable nested KVM (creating a KVM vCPU hit a
   host kernel BUG), so all runs used TCG. Three of 24 guest boots logged
   one early-boot KASAN report in `handle_edge_irq` while the CPU was being
   identified (`identify_cpu`), seconds before GMTP loads. It comes from the
   emulated boot, not from GMTP.
2. The client stops at the server's CLOSE or after `IDLE` (default 5) s
   without data.
3. GMTP has no in-protocol fragmentation: keep `chunk-size` at or below
   1400 bytes.
