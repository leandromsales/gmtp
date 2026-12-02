// SPDX-License-Identifier: AGPL-3.0-only
// Transport 4 (#119): Chrome Direct Sockets API inside an Isolated Web App.
// No gateway: GMTP-over-UDP (spec #62) unicast to the server/relay, and a multicast group join
// to receive the relay's multicast copy of the flow. Needs the IWA permissions policies in
// examples/iwa/manifest.webmanifest (direct-sockets, direct-sockets-private, direct-sockets-multicast).
import { BaseTransport } from './common.mjs';
import { buildPacket, PacketType } from '../gmtp-wire.mjs';

export class DirectSocketsTransport extends BaseTransport {
  /**
   * @param {{serverAddress:string, serverPort:number, multicastGroup?:string, localPort?:number, UDPSocketImpl?:any}} o
   */
  constructor({ serverAddress, serverPort, multicastGroup, localPort = 0, UDPSocketImpl = globalThis.UDPSocket }) {
    super('direct-sockets');
    Object.assign(this, { serverAddress, serverPort, multicastGroup, localPort, UDP: UDPSocketImpl });
  }
  async open() {
    if (!this.UDP) throw new Error('Direct Sockets API unavailable (needs an Isolated Web App)');
    // Bound-mode socket: receives multicast and unicast replies; sends with explicit remoteAddress.
    const sock = (this.sock = new this.UDP({
      localAddress: '0.0.0.0', localPort: this.localPort,
      ...(this.multicastGroup ? { multicastAllowAddressSharing: true } : {}),
    }));
    const info = await sock.opened;
    this.writer = info.writable.getWriter();
    if (this.multicastGroup) {
      if (!info.multicastController) throw new Error('multicast not permitted: add "direct-sockets-multicast" to the manifest');
      await info.multicastController.joinGroup(this.multicastGroup);
      this.mc = info.multicastController;
    }
    this.#pump(info.readable);
    return this;
  }
  async #pump(readable) {
    const r = readable.getReader();
    for (;;) { const { value, done } = await r.read(); if (done) { this.closed = true; this.onClose(); return; } this.onPacket(new Uint8Array(value.data)); }
  }
  /** "Subscribe" = send a GMTP REQUEST to the server/relay (unicast); data arrives by multicast and/or unicast. */
  subscribe(flowHex) { return this.#send(buildPacket({ type: PacketType.REQUEST, flowname: flowHex })); }
  unsubscribe(flowHex) { return this.#send(buildPacket({ type: PacketType.CLOSE, flowname: flowHex })); }
  sendControl() { /* no gateway: control is GMTP itself */ }
  requestStats() { /* telemetry is computed locally from packets */ }
  #send(bytes) { return this.writer.write({ data: bytes, remoteAddress: this.serverAddress, remotePort: this.serverPort }); }
  async close() { try { if (this.mc && this.multicastGroup) await this.mc.leaveGroup(this.multicastGroup); } finally { await this.sock?.close(); } }
}
