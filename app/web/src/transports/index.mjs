// SPDX-License-Identifier: AGPL-3.0-only
export { WebSocketTransport } from './websocket.mjs';
export { WebTransportTransport } from './webtransport.mjs';
export { RtcDataChannelTransport, DATA_CHANNEL_OPTIONS } from './webrtc.mjs';
export { DirectSocketsTransport } from './directsockets.mjs';

/** Preferred order: no-gateway IWA, then QUIC datagrams, then WebRTC, then WebSocket. */
export function selectTransportOrder(env = globalThis) {
  const order = [];
  if (typeof env.UDPSocket === 'function') order.push('direct-sockets');
  if (typeof env.WebTransport === 'function') order.push('webtransport');
  if (typeof env.RTCPeerConnection === 'function') order.push('webrtc');
  if (typeof env.WebSocket === 'function') order.push('websocket');
  return order;
}
