# gst-plugin-gmtp

GStreamer 1.x elements that carry media over GMTP, the Global Media
Transmission Protocol. Version 0.5.0 supports two transports, selected
by the `transport` property (`auto`, `kernel`, or `udp`):

* Linux kernel sockets (`socket(AF_INET, SOCK_GMTP=7, IPPROTO_GMTP=100)`,
  socket options at `SOL_GMTP=300`, numbers from `app/include/gmtp.h`),
  on a kernel built with `CONFIG_GMTP`.
* Portable [`libgmtp`](../../../docs/platforms/libgmtp.md) (GMTP-over-UDP
  Profile 1), which builds on Linux, macOS, Windows and FreeBSD without
  Linux kernel headers.

`transport=auto` (the default) uses the kernel backend when it is
compiled in and a `SOCK_GMTP` socket can be created, and otherwise
libgmtp. Setting `relay` also forces the libgmtp path.

A working end-to-end kernel setup, with a relay, is in
[`../demo/`](../demo/README.md). Element reference:
[`docs/platforms/gstreamer.md`](../../../docs/platforms/gstreamer.md).

License: AGPL-3.0-only (see `COPYING.AGPL-3.0` at the repository root).

## Elements

| Element | Role | Socket |
| --- | --- | --- |
| `gmtpserversink` | Media server: sends the pipeline to every connected client | `bind` + `listen` + `accept`, one `send` per datagram per client |
| `gmtpclientsrc` | Media client: receives from a server | `connect` + `recv` |
| `gmtpserversrc` | Receives from one client that pushes media (upload) | `bind` + `listen` + `accept` + `recv` |
| `gmtpclientsink` | Pushes media to a `gmtpserversrc` | `connect` + `send` |

Behind a GMTP relay (GMTP-Inter on a router), the server sees one
connection per relay, not one per client: the kernel fans the flow out.

## Properties

Common to all four elements:

| Property | Default | Meaning |
| --- | --- | --- |
| `transport` | `auto` | `auto`, `kernel` (Linux `SOCK_GMTP`) or `udp` (`libgmtp`). |
| `relay` | empty | GMTP-over-UDP relay as `host:port` or `[IPv6]:port`. When set, clients connect through this relay and `auto` selects libgmtp. |
| `flowname` | `1234567812345678` | Flow name, up to 16 bytes, zero padded. Server and clients of one stream must agree. |
| `max-tx-rate` | `0` | Maximum transmit rate in bytes/s. `0` keeps the backend default (unlimited). |
| `media-rate` | `0` | Media rate in wire bytes/s. `0` keeps the backend default. |
| `port` | `5001` | Server port (kernel GMTP port or UDP port). |
| `close-socket` | `true` | Close sockets when the element stops. |

Sinks (`gmtpserversink`, `gmtpclientsink`):

| Property | Default | Meaning |
| --- | --- | --- |
| `chunk-size` | `1316` | Maximum payload per `send()`. Buffers are split into datagrams of at most `min(chunk-size, MSS, 1400)` bytes. 1316 = 7 MPEG-TS packets of 188 bytes. |
| `bytes-sent`, `packets-sent` | read-only | Payload bytes and datagrams sent. |

`gmtpserversink` only:

| Property | Default | Meaning |
| --- | --- | --- |
| `min-clients` | `1` | Clients to accept before the sink finishes starting, so a live source does not lose its first frames. `0` starts at once. |
| `wait-connections` | `false` | Keep accepting new clients while streaming. |
| `num-clients` | read-only | Clients connected now. |

Sources (`gmtpclientsrc`, `gmtpserversrc`):

| Property | Default | Meaning |
| --- | --- | --- |
| `caps` | none | Caps pushed downstream as a CAPS event, for example `video/mpegts,systemstream=true,packetsize=188`. |
| `idle-timeout` | `0` | Seconds without data, once data has arrived, before EOS. `0` waits forever. The source also sends EOS when the peer closes. |
| `bytes-received`, `packets-received` | read-only | Payload bytes and datagrams received. |

`gmtpclientsrc` and `gmtpclientsink` also have `host` (default `127.0.0.1`)
and `connect-retries` (default 30, one per second).

Sources are live, in TIME format, with `do-timestamp`: every buffer gets a
PTS from the pipeline clock when its datagram arrives. Sinks send on the
streaming thread with the buffer mapped for the whole call. A client whose
`send()` fails is closed and removed; the stream goes on for the others.

## Build

Debian 13 / Ubuntu 24.04 or later:

```sh
sudo apt install build-essential autoconf automake libtool pkg-config \
  libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev gstreamer1.0-tools gstreamer1.0-plugins-base
cd app/gstreamer/gst-plugin-gmtp
./autogen.sh
make
export GST_PLUGIN_PATH=$PWD/src/.libs
gst-inspect-1.0 gmtp
```

`gst-inspect-1.0 gmtp` lists the four elements. GStreamer 1.20 or newer is
required; the build and the demo were checked with Debian 13's 1.26.2.
`app/AGENTS.md` asks development builds to use the pinned checkout in
`tools/gstreamer`; to do that, put its prefix first in `PKG_CONFIG_PATH`,
`PATH` and `LD_LIBRARY_PATH` before `./autogen.sh`.

## Pipelines

Server, a live H.264 + AAC test stream in MPEG-TS:

```sh
gst-launch-1.0 -e videotestsrc is-live=true ! video/x-raw,width=640,height=360 \
  ! x264enc tune=zerolatency ! h264parse ! mpegtsmux alignment=7 name=mux \
  ! gmtpserversink port=5001 flowname=1234567812345678 wait-connections=true \
  audiotestsrc is-live=true ! voaacenc ! aacparse ! mux.
```

Client, play it:

```sh
gst-launch-1.0 gmtpclientsrc host=10.10.1.2 port=5001 \
  caps="video/mpegts,systemstream=true,packetsize=188" \
  ! tsdemux ! h264parse ! avdec_h264 ! autovideosink
```

Replay an MPEG-TS file in real time (paced by its PCR):

```sh
gst-launch-1.0 -e filesrc location=clip.ts ! tsparse set-timestamps=true alignment=7 \
  ! gmtpserversink port=5001 sync=true
```

GMTP-over-UDP (no kernel module):

```sh
gst-launch-1.0 -e videotestsrc is-live=true num-buffers=60 !   video/x-raw,width=320,height=240 ! x264enc tune=zerolatency !   mpegtsmux alignment=7 !   gmtpserversink transport=udp port=61230 wait-connections=true
```

```sh
gst-launch-1.0 gmtpclientsrc transport=udp host=127.0.0.1 port=61230   caps="video/mpegts,systemstream=true,packetsize=188"   ! tsdemux ! h264parse ! avdec_h264 ! autovideosink
```

## Limits

1. One GMTP flow per element. Multi-rendition, ABR and the article-2
   application are tracked in issue #48.
2. Sharing one GMTP socket or flowname between processes is issue #18.
3. Datagrams are capped at 1400 bytes; GMTP has no in-protocol
   fragmentation.
