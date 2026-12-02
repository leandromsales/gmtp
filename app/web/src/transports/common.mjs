// SPDX-License-Identifier: AGPL-3.0-only
// Shared pieces of every browser transport. All transports expose the same interface
// so the WASM core (#115) and the player (#121) never care which one is active:
//   await t.open(); t.subscribe(flowHex); t.onPacket = (Uint8Array) => {}; t.onControl = (obj) => {}; t.close()
export class BaseTransport {
  constructor(name) { this.name = name; this.onPacket = () => {}; this.onControl = () => {}; this.onClose = () => {}; this.closed = false; }
  subscribe(flowHex) { return this.sendControl({ op: 'subscribe', flowname: flowHex }); }
  unsubscribe(flowHex) { return this.sendControl({ op: 'unsubscribe', flowname: flowHex }); }
  requestStats() { return this.sendControl({ op: 'stats' }); }
}
export const encodeControl = (m) => JSON.stringify(m);
export const decodeControl = (s) => JSON.parse(s);
