# GMTP over WebTransport (HTTP/3 QUIC datagrams)

Primary browser path (issue #116). One GMTP packet per QUIC datagram; control on the first bidirectional stream.

1. `./run-gateway.sh` creates a 13-day ECDSA P-256 certificate and prints its SHA-256 hash.
2. Start the gateway with `gateway.webtransport.toml` (production gateway: #116).
3. Serve this folder over HTTP (`python3 -m http.server`) and open `client.html?hash=<base64 hash>` in Chrome or Firefox.

Client code: `src/transports/webtransport.mjs` (unit-tested against a mock `WebTransport`).
