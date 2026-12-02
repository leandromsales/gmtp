// SPDX-License-Identifier: AGPL-3.0-only
// Transport 3 (#118): WebSocket (TCP/TLS) compatibility fallback.
import { BaseTransport, encodeControl, decodeControl } from './common.mjs';

export class WebSocketTransport extends BaseTransport {
  constructor(url, { WebSocketImpl = globalThis.WebSocket } = {}) {
    super('websocket'); this.url = url; this.WS = WebSocketImpl;
  }
  open() {
    return new Promise((resolve, reject) => {
      const ws = (this.ws = new this.WS(this.url, 'gmtp.v1'));
      ws.binaryType = 'arraybuffer';
      ws.onopen = () => resolve(this);
      ws.onerror = (e) => reject(e instanceof Error ? e : new Error('WebSocket error'));
      ws.onclose = () => { this.closed = true; this.onClose(); };
      ws.onmessage = (ev) => {
        if (typeof ev.data === 'string') this.onControl(decodeControl(ev.data));
        else this.onPacket(new Uint8Array(ev.data));
      };
    });
  }
  sendControl(m) { this.ws.send(encodeControl(m)); }
  close() { this.ws?.close(); }
}
