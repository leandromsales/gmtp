// SPDX-License-Identifier: AGPL-3.0-only
// Transport 1 (#116): WebTransport over HTTP/3. One GMTP packet per QUIC datagram,
// plus one reliable bidirectional stream carrying newline-delimited JSON control messages.
import { BaseTransport, encodeControl, decodeControl } from './common.mjs';

export class WebTransportTransport extends BaseTransport {
  constructor(url, { serverCertificateHashes, WebTransportImpl = globalThis.WebTransport } = {}) {
    super('webtransport'); this.url = url; this.WT = WebTransportImpl; this.hashes = serverCertificateHashes;
  }
  async open() {
    const opts = this.hashes ? { serverCertificateHashes: this.hashes.map((value) => ({ algorithm: 'sha-256', value })) } : {};
    const wt = (this.wt = new this.WT(this.url, opts));
    await wt.ready;
    wt.closed.then(() => { this.closed = true; this.onClose(); }, () => { this.closed = true; this.onClose(); });
    const ctl = await wt.createBidirectionalStream();
    this.ctlWriter = ctl.writable.getWriter();
    this.#pump(wt.datagrams.readable, (v) => this.onPacket(v));
    this.#pumpLines(ctl.readable);
    return this;
  }
  async #pump(readable, cb) {
    const r = readable.getReader();
    for (;;) { const { value, done } = await r.read(); if (done) return; cb(value); }
  }
  async #pumpLines(readable) {
    const r = readable.getReader(); const dec = new TextDecoder(); let acc = '';
    for (;;) {
      const { value, done } = await r.read(); if (done) return;
      acc += dec.decode(value, { stream: true });
      let i; while ((i = acc.indexOf('\n')) >= 0) { const line = acc.slice(0, i); acc = acc.slice(i + 1); if (line) this.onControl(decodeControl(line)); }
    }
  }
  /** Max GMTP packet size the gateway may send in one datagram. */
  get maxDatagramSize() { return this.wt?.datagrams?.maxDatagramSize; }
  sendControl(m) { return this.ctlWriter.write(new TextEncoder().encode(encodeControl(m) + '\n')); }
  close() { this.wt?.close(); }
}
