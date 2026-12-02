# GMTP over WebSocket (runnable now, zero dependencies)

Compatibility fallback (issue #118). Runs end-to-end on one machine with Node >= 20:

```sh
node ../synthetic-source.mjs &                      # GMTP source on udp://127.0.0.1:5001 (stand-in for gmtpserversink)
UPSTREAM=127.0.0.1:5001 PORT=8443 node ../../src/ws-server.mjs &   # edge gateway
python3 -m http.server 8080 --directory ../..       # serve the page
# open http://localhost:8080/examples/websocket/client.html
```
Open the page in two tabs: `curl localhost:8443/stats` shows `upstreamOpens: 1` for two viewers.
Behind nginx/Caddy use `proxy_set_header Upgrade $http_upgrade; proxy_set_header Connection "upgrade";` for `wss://`.
