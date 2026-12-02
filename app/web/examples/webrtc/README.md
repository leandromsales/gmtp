# GMTP over a WebRTC DataChannel

Universal fallback (issue #117): `{ordered:false, maxRetransmits:0}` DataChannel for GMTP packets
and a reliable `gmtp-ctl` channel for JSON control. Signaling is one HTTPS POST (offer -> answer).
Configuration reference: `gateway.webrtc.toml`. Client: `src/transports/webrtc.mjs`
(unit-tested with a mock `RTCPeerConnection`, including the exact channel options).
