# GMTP in the web browser

Status: architecture and reference code (companion track of the multi-OS umbrella, issue #58).
Tracking: epic #114; WASM core #115; WebTransport #116; WebRTC #117; WebSocket #118; Direct Sockets / IWA #119;
GStreamer live ingest proxy #120; player and live showcase #121.
Licence: AGPL-3.0-only (documentation and web code); kernel-derived code stays GPL-2.0-only.

## 1. The problem

A browser page cannot do what GMTP needs on the wire:

| Need | Plain web page | Why |
| --- | --- | --- |
| Raw IP protocol 100 (or 254) | no | no raw sockets |
| UDP / multicast join | no | no UDP API, no IGMP/MLD |
| Unordered, loss-tolerant datagrams | only through WebTransport / WebRTC | the web platform exposes them to a *server*, not to a LAN peer |

So the browser track has two parts: a **portable GMTP core compiled to WebAssembly** on the client, and a **last-hop
transport** to a node that speaks real GMTP (IP protocol 100/254 or GMTP-over-UDP, #62) and multicast on the network.
The one exception is a signed **Isolated Web App** with the Direct Sockets API, which can speak UDP and join multicast groups itself.

## 2. Architecture

```mermaid
flowchart LR
  SRC["External live source<br/>YouTube / HLS / RTMP / SRT / RTSP / camera"] --> ING["GStreamer ingest proxy<br/>run-live-proxy.sh<br/>MPEG-TS 7x188 B"]
  ING -- "gmtpserversink (GMTP server)" --> RELAY["GMTP-Inter relay<br/>+ browser edge gateway"]
  RELAY -- "ONE upstream flow" --> UP((backbone))
  RELAY -- "WebTransport datagrams" --> T1["Tab A (WASM core)"]
  RELAY -- "WebRTC DataChannel" --> T2["Tab B (WASM core)"]
  RELAY -- "WebSocket" --> T3["Tab C (WASM core)"]
  RELAY -- "LAN multicast group" --> MC((multicast))
  MC --> IWA["Chrome IWA<br/>Direct Sockets UDP + joinGroup"]
```

```
 live source -> [ingest proxy] -> GMTP server ==(1 flow)==> relay/gateway --+--> tab A  (WebTransport)
                                                                           +--> tab B  (WebRTC DC)
                                                                           +--> tab C  (WebSocket)
                                                                           +--> multicast group --> IWA tabs (Direct Sockets, no gateway)
```

### 2.1 One stream per network

This is the property the whole design protects:

1. Tab A presses Play. The page asks the gateway to `subscribe` to flow `F`. The gateway has no viewers for `F`, so it
   sends **one** GMTP `Request` upstream (the relay negotiates Register/Route/RequestNotify with the server) and replies
   `{"op":"subscribed","upstream":"opened","viewers":1}`.
2. Tab B (same host or another host on the LAN) presses Play. The gateway already has `F`; it only adds a local
   subscriber and replies `"upstream":"shared","viewers":2`. **No second upstream request is sent.**
3. Every Data packet that arrives from upstream is copied to each subscribed session. Upstream bandwidth is constant.
4. When the last viewer leaves, the gateway sends GMTP `Close` upstream.
5. IWA tabs skip the gateway for data: they join the relay's multicast group, so the LAN carries one multicast copy for any number of tabs.

This is implemented and tested in `app/web/src/gateway-core.mjs` (`test/ws-gateway.test.mjs`: three tabs, `requests === 1`,
identical packet sequences, `Close` only after the last viewer).

## 3. The four browser transports

| | WebTransport (#116) | WebRTC DataChannel (#117) | WebSocket (#118) | Direct Sockets, IWA (#119) |
| --- | --- | --- | --- | --- |
| Underlying | HTTP/3 over QUIC (UDP) | SCTP over DTLS over UDP (ICE) | TCP + TLS | raw UDP, multicast |
| Semantics | unreliable, unordered datagrams | `ordered:false`, `maxRetransmits:0` | reliable, ordered | UDP datagrams |
| Head-of-line blocking | none for datagrams | none (unreliable mode) | **yes** (last hop only) | none |
| Gateway needed | yes | yes (+ signaling POST) | yes | **no** |
| Multicast receive | via gateway fan-out | via gateway fan-out | via gateway fan-out | **native `joinGroup`** |
| Works behind UDP-blocking firewalls | no | no | **yes** | no |
| Availability | Chromium, Firefox; Safari per release status | all modern browsers | everywhere | Chrome IWA only |
| Max datagram | `datagrams.maxDatagramSize` (~1200 B) | about 1200 B recommended | frame up to 64 KiB (reference limit) | MTU |
| Recommended role | **primary** | universal fallback | corporate fallback | LAN / kiosk / enterprise |
| Client code | `src/transports/webtransport.mjs` | `src/transports/webrtc.mjs` | `src/transports/websocket.mjs` | `src/transports/directsockets.mjs` |

Automatic order used by the player (`selectTransportOrder`): Direct Sockets -> WebTransport -> WebRTC -> WebSocket.
All transports implement the same interface (`open`, `subscribe`, `unsubscribe`, `onPacket`, `onControl`, `close`), so the
WASM core and the player do not change between them.

### 3.1 WebTransport (primary)
Each QUIC datagram carries exactly one GMTP packet. A bidirectional stream opened by the client carries newline-delimited
JSON control messages. Development certificates use `serverCertificateHashes` (self-signed ECDSA P-256, at most 14 days;
`examples/webtransport/run-gateway.sh` generates one and prints the hash). A GMTP packet must fit in one datagram, so
the ingest proxy `chunk-size` (default 1316) is reduced or the gateway re-fragments when `maxDatagramSize` is smaller.

### 3.2 WebRTC DataChannel
`gmtp-data` is created with `{ordered:false, maxRetransmits:0}`; `gmtp-ctl` is a normal reliable channel for JSON.
Signaling is a single `POST /gmtp/rtc/offer` (`{sdp,type}` -> `{sdp,type}`) on the gateway. No STUN/TURN by default (zero cost).

### 3.3 WebSocket
Subprotocol `gmtp.v1`. Binary message = one GMTP packet; text message = JSON control. Slow consumers lose Data packets
once their send backlog exceeds the high-water mark (live semantics); memory never grows without bound. Terminate TLS at
nginx/Caddy for `wss://`.

### 3.4 Chrome Direct Sockets API (Isolated Web App)
Included by decision of Leandro (2 Dec 2026). Facts to respect:
- Only available inside an **IWA** (not in ordinary tabs). The app is distributed as a Signed Web Bundle (`.swbn`, ed25519).
- Manifest `permissions_policy`: `direct-sockets`, `direct-sockets-private`, `cross-origin-isolated`, plus `direct-sockets-multicast` for multicast (see `examples/iwa/manifest.webmanifest`, validated by a test).
- Multicast = bound-mode `UDPSocket` + `multicastController.joinGroup(group)`; options such as `multicastTimeToLive` / `multicastAllowAddressSharing` need the multicast policy or throw `NotAllowedError`.
- Availability depends on Chrome version, OS and IWA deployment (originally ChromeOS; enterprise policy elsewhere): re-verify before shipping and keep the compatibility table in `examples/iwa/README.md` current.
- Only the UDP encapsulation of GMTP is possible (raw protocol 100/254 stays out of reach of the browser).
- The signing key never enters the repository (`build.sh` keeps it in `~/.gmtp-iwa`).
- If `UDPSocket` is undefined the same app falls back to the gateway transports.

## 4. Protocol framing

### 4.1 GMTP packet (reference codec: `app/web/src/gmtp-wire.mjs`)
Fixed header, 32 bytes, network byte order, most significant bit first:

```
 0                   1                   2                   3
 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|Ver|  Type   |      Header Length    |       Server RTT      |P|R|
+---------------------------------------------------------------+
|          Source Port          |       Destination Port        |
|                        Sequence Number                        |
|                       Transmission Rate                       |
|                  Data Flow Name (128 bits, 16 bytes)          |
+===============================================================+
|  per-type variable part (DATA: 4-byte timestamp) | payload ... |
```
`Header Length` is the whole header (fixed + variable) in bytes, so a DATA packet has `hdrlen = 36` and the payload starts at byte 36.
Type numbers follow `enum gmtp_pkt_type` in `linux/.../uapi/linux/gmtp.h` (REQUEST=0 ... DATA=8, ACK=9, DATAACK=10, CLOSE=16, RESET=17, FEEDBACK=18, ...).
Golden vector (tested): `DATA, V=1, RTT=0x123, R=1, seq=7, sport=5001, dport=5002, rate=1000, tstamp=99, flow="1234567812345678", payload 01 02 03`
= `5009048d 1389138a 00000007 000003e8 31323334353637383132333435363738 00000063 010203`.

The Linux struct uses C bitfields; the C core (#61) and its golden vectors (#67) are the authority. This codec follows the
protocol diagram and **must** be re-verified against those vectors when they land; the WASM codec (#115) has to be byte-identical to both.

### 4.2 Flow names
16 bytes. `gmtpserversink flowname=1234567812345678` is 16 ASCII characters. On the web control plane a flow is written as 32 lowercase hex characters (`31323334...`).

### 4.3 Carrying GMTP packets over each transport

| Transport | Data plane | Control plane |
| --- | --- | --- |
| WebTransport | one packet per datagram | JSON lines on first bidi stream |
| WebRTC | one packet per `gmtp-data` message | JSON on `gmtp-ctl` |
| WebSocket | one packet per binary message | JSON in text messages |
| Direct Sockets | one packet per UDP datagram (GMTP-over-UDP, #62) | GMTP itself (`Request`, `Close`) |
| Byte streams (fallback, e.g. WebTransport stream) | `u16 BE length` + packet (`frameLengthPrefixed`, `LengthPrefixedDecoder`) | same |

Control messages (JSON): `subscribe {flowname}`, `unsubscribe {flowname}`, `stats`, `ping`; gateway replies `subscribed {flowname, viewers, upstream: "opened"|"shared"}`, `viewers`, `stats`, `pong`, `error {message}`.

### 4.4 Media payload
The demo payload is **MPEG-TS in 1316-byte chunks (7 x 188 B)**, produced by `mpegtsmux alignment=7` (same as `app/gstreamer/demo`). The player demuxes TS in a worker and decodes with WebCodecs (MSE fallback), see #121.

## 5. GStreamer live ingest proxy (#120)

`app/gstreamer/demo/run-live-proxy.sh` is the ingest side: *any* live source in, MPEG-TS over `gmtpserversink` out.

```sh
SOURCE_KIND=synthetic ./run-live-proxy.sh                                  # no network
SOURCE_KIND=hls SOURCE_URL=https://example/live.m3u8 ./run-live-proxy.sh
SOURCE_KIND=youtube SOURCE_URL='https://www.youtube.com/watch?v=...' ./run-live-proxy.sh
SOURCE_KIND=rtmp SOURCE_URL=rtmp://host/app/key ./run-live-proxy.sh
SOURCE_KIND=srt  SOURCE_URL=srt://host:9000 ./run-live-proxy.sh
```
- HLS/YouTube: `yt-dlp -g` resolves the media playlist (re-resolved on every restart, URLs expire); `hlsdemux` passes TS segments through without re-encoding.
- RTMP/RTSP: remux H.264 + AAC into TS without re-encoding. SRT: TS passes through. `uri`: universal decode + re-encode (slow).
- The script restarts the pipeline when the source ends (`RETRY=1`).
- Only proxy streams you are authorised to redistribute; YouTube is subject to its Terms of Service. CI uses synthetic feeds only.
- `DRY_RUN=1` prints the pipeline; `SINK_KIND=file|stdout|fake` allows testing without a GMTP kernel.

## 6. Live showcase on leandro.world/gmtp (#121)
The static player ships with the site at no extra cost. A live public feed needs an always-on ingest + gateway reachable
from the internet (HTTPS/WSS plus UDP for WebTransport/WebRTC). **Any cloud server, domain, certificate or paid service
requires a cost forecast and Leandro's explicit approval before spend.** Until then the page shows a recorded loop and a
one-command local stack, and degrades gracefully when no live relay is reachable.

## 7. What exists today and what is next

| Piece | State |
| --- | --- |
| Wire codec, framing, TS helpers | done, tested (`app/web/test/wire.test.mjs`) |
| Gateway core (one upstream per flow, fan-out, slow-consumer policy) | done, tested |
| WebSocket reference gateway + synthetic GMTP source (runnable) | done, tested end to end |
| WebTransport / WebRTC / Direct Sockets client transports | done, tested against API mocks |
| IWA manifest, build script, example app | done (manifest tested; install needs an IWA-capable Chrome) |
| WebTransport / WebRTC gateway listeners | configs and clients done; production listeners in #116 / #117 |
| Live proxy script | done, tested (dry-run for all sources, real synthetic ingest to TS file) |
| WASM core | #115 (needs shared core #61) |
| Player (WebCodecs / MSE) + telemetry + live showcase | #121 |

## 8. Running the tests
```sh
cd app/web && npm test          # node >= 20, no dependencies; 23 tests
```
