# GMTP in an Isolated Web App (Direct Sockets API)

Native GMTP-over-UDP and **multicast** straight from Chrome, with **no gateway** (issue #119).

## Requirements (verify against the current Chrome documentation)
- Direct Sockets exist only inside an **Isolated Web App**, never in a normal tab.
- Manifest `permissions_policy` (see `manifest.webmanifest`): `direct-sockets`, `direct-sockets-private`,
  `cross-origin-isolated`, and for multicast also `direct-sockets-multicast`.
- Multicast needs a bound-mode `UDPSocket` and `multicastController.joinGroup()`; support is per Chrome
  version and platform (IWAs started on ChromeOS; desktop availability and enterprise policy vary). The
  player automatically falls back to WebTransport -> WebRTC -> WebSocket when `UDPSocket` is undefined.

## Build and run (zero cost)
```sh
./build.sh                 # assembles dist/
SIGN=1 ./build.sh          # also creates dist/gmtp-iwa.swbn (local ed25519 key in ~/.gmtp-iwa, never committed)
```
Dev mode (no signing): serve `dist/` and install it as an IWA with Chrome's dev-mode proxy
(`chrome://web-app-internals` -> *Install IWA via Dev Mode Proxy*), or launch with
`--install-isolated-web-app-from-url=http://localhost:8080`.
Then open the app, enter `server:port`, the relay's multicast group and the flow name, press **Play**.

## Security model
- The permission policies are explicit and limited to `self`; no data leaves the LAN unless you point the app elsewhere.
- Only private-network destinations are reachable without `direct-sockets-private` being granted by the manifest.
- Raw IP protocol 100/254 is **not** reachable from a browser; the IWA uses the UDP encapsulation of #62.
- Signing keys stay outside the repository.

## Tests
`node --test ../../test/` (manifest policy test + `DirectSocketsTransport` against a mock `UDPSocket`).
