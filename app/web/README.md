# GMTP in the browser: reference code, examples and tests

Companion track of #58, epic #114. Architecture: [`docs/web-browser-gmtp.md`](../../docs/web-browser-gmtp.md).
No dependencies; Node >= 20.

```
src/gmtp-wire.mjs          GMTP packet codec, flow names, length-prefix framing, MPEG-TS check, control messages
src/gateway-core.mjs       one upstream flow per flow name, local fan-out, slow-consumer policy
src/ws-server.mjs          dependency-free RFC 6455 WebSocket edge gateway (subprotocol gmtp.v1) + /stats
src/transports/            WebSocket, WebTransport, WebRTC DataChannel, Direct Sockets (same interface)
examples/synthetic-source  GMTP-over-UDP test source (stand-in for gmtpserversink)
examples/websocket         runnable end to end (README + client.html)
examples/webtransport      client, gateway config, certificate helper
examples/webrtc            client, gateway config
examples/iwa               Isolated Web App: manifest (Direct Sockets policies), page, worker, build/sign script
../gstreamer/demo/run-live-proxy.sh   live ingest proxy (YouTube/HLS/RTMP/SRT/RTSP/synthetic -> gmtpserversink)
```

## Tests
```sh
npm test      # wire codec + fuzz, gateway fan-out, WebSocket end to end, transports vs mocks, IWA manifest, live proxy
```
Covered: golden vector, round trip of all packet types, malformed/fuzz input, length-prefix framing at arbitrary chunk
boundaries, "N tabs -> one upstream request", `Close` only after the last viewer, slow consumers, mock `WebTransport` /
`RTCPeerConnection` (asserts `ordered:false, maxRetransmits:0`) / `UDPSocket` + multicast, IWA permission policies, and the
real synthetic GStreamer ingest (valid MPEG-TS, whole 1316-byte chunks; skipped if GStreamer/x264 are missing).

## Quick start (WebSocket)
See [`examples/websocket/README.md`](examples/websocket/README.md).

## Status of the production pieces
The WASM core (#115), production WebTransport/WebRTC gateway listeners (#116, #117) and the player (#121) are tracked in the epic.
