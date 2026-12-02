// SPDX-License-Identifier: AGPL-3.0-only
// Transport 2 (#117): WebRTC DataChannel, unordered and with maxRetransmits=0 (UDP-like semantics),
// plus a reliable "gmtp-ctl" channel for JSON control. Signaling is a single HTTPS POST (offer -> answer).
import { BaseTransport, encodeControl, decodeControl } from './common.mjs';

export const DATA_CHANNEL_OPTIONS = Object.freeze({ ordered: false, maxRetransmits: 0 });

export class RtcDataChannelTransport extends BaseTransport {
  constructor(signalUrl, { RTCPeerConnectionImpl = globalThis.RTCPeerConnection, fetchImpl = globalThis.fetch, iceServers = [] } = {}) {
    super('webrtc'); this.signalUrl = signalUrl; this.PC = RTCPeerConnectionImpl; this.fetch = fetchImpl; this.iceServers = iceServers;
  }
  async open() {
    const pc = (this.pc = new this.PC({ iceServers: this.iceServers }));
    const data = (this.data = pc.createDataChannel('gmtp-data', { ...DATA_CHANNEL_OPTIONS }));
    const ctl = (this.ctl = pc.createDataChannel('gmtp-ctl'));
    data.binaryType = 'arraybuffer';
    data.onmessage = (ev) => this.onPacket(new Uint8Array(ev.data));
    ctl.onmessage = (ev) => this.onControl(decodeControl(ev.data));
    const opened = Promise.all([data, ctl].map((ch) => new Promise((res) => { ch.onopen = res; })));
    const offer = await pc.createOffer();
    await pc.setLocalDescription(offer);
    const resp = await this.fetch(this.signalUrl, {
      method: 'POST', headers: { 'content-type': 'application/json' },
      body: JSON.stringify({ sdp: pc.localDescription.sdp, type: pc.localDescription.type }),
    });
    if (!resp.ok) throw new Error(`signaling failed: HTTP ${resp.status}`);
    await pc.setRemoteDescription(await resp.json());
    await opened;
    data.onclose = ctl.onclose = () => { this.closed = true; this.onClose(); };
    return this;
  }
  sendControl(m) { this.ctl.send(encodeControl(m)); }
  close() { this.pc?.close(); }
}
