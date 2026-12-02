// SPDX-License-Identifier: AGPL-3.0-only
// Dependency-free RFC 6455 WebSocket server + GMTP edge gateway reference (subprotocol "gmtp.v1").
// Binary frame = one GMTP packet; text frame = JSON control message.
// Use behind a TLS-terminating reverse proxy for wss:// (docs/web-browser-gmtp.md).
import http from 'node:http';
import crypto from 'node:crypto';
import dgram from 'node:dgram';
import { GatewayCore } from './gateway-core.mjs';
import { parseControl, GmtpError } from './gmtp-wire.mjs';

const GUID = '258EAFA5-E914-47DA-95CA-C5AB0DC85B11';
export const SUBPROTOCOL = 'gmtp.v1';
const MAX_FRAME = 1 << 16;

function encodeFrame(opcode, payload) {
  const len = payload.length;
  let head;
  if (len < 126) head = Buffer.from([0x80 | opcode, len]);
  else if (len < 65536) { head = Buffer.alloc(4); head[0] = 0x80 | opcode; head[1] = 126; head.writeUInt16BE(len, 2); }
  else { head = Buffer.alloc(10); head[0] = 0x80 | opcode; head[1] = 127; head.writeBigUInt64BE(BigInt(len), 2); }
  return Buffer.concat([head, payload]);
}

class WsSession {
  constructor(socket, gateway) {
    this.socket = socket; this.gateway = gateway; this.buf = Buffer.alloc(0); this.frag = null; this.closed = false;
    socket.on('data', (d) => this.#onData(d));
    socket.on('close', () => this.#cleanup());
    socket.on('error', () => this.#cleanup());
  }
  send(bytes) { if (!this.closed) this.socket.write(encodeFrame(0x2, Buffer.from(bytes.buffer, bytes.byteOffset, bytes.byteLength))); }
  control(msg) { if (!this.closed) this.socket.write(encodeFrame(0x1, Buffer.from(JSON.stringify(msg)))); }
  backlog() { return this.socket.writableLength; }
  #cleanup() { if (this.closed) return; this.closed = true; this.gateway.core.removeSession(this); }
  #fail(code = 1002) {
    const p = Buffer.alloc(2); p.writeUInt16BE(code);
    this.socket.end(encodeFrame(0x8, p)); this.#cleanup();
  }
  #onData(d) {
    this.buf = Buffer.concat([this.buf, d]);
    for (;;) {
      if (this.buf.length < 2) return;
      const b0 = this.buf[0], b1 = this.buf[1];
      const fin = !!(b0 & 0x80), opcode = b0 & 0x0f, masked = !!(b1 & 0x80);
      let len = b1 & 0x7f, off = 2;
      if (!masked) return this.#fail(1002); // clients MUST mask
      if (len === 126) { if (this.buf.length < 4) return; len = this.buf.readUInt16BE(2); off = 4; }
      else if (len === 127) { if (this.buf.length < 10) return; len = Number(this.buf.readBigUInt64BE(2)); off = 10; }
      if (len > MAX_FRAME) return this.#fail(1009);
      if (this.buf.length < off + 4 + len) return;
      const mask = this.buf.subarray(off, off + 4);
      const data = Buffer.from(this.buf.subarray(off + 4, off + 4 + len));
      for (let i = 0; i < data.length; i++) data[i] ^= mask[i & 3];
      this.buf = this.buf.subarray(off + 4 + len);
      if (opcode === 0x8) { this.socket.end(encodeFrame(0x8, data.subarray(0, 2))); this.#cleanup(); return; }
      if (opcode === 0x9) { this.socket.write(encodeFrame(0xa, data)); continue; }
      if (opcode === 0xa) continue;
      if (opcode === 0x0 || opcode === 0x1 || opcode === 0x2) {
        const startOp = opcode === 0 ? this.frag?.op : opcode;
        if (startOp === undefined) return this.#fail(1002);
        this.frag = { op: startOp, parts: [...(opcode === 0 ? this.frag.parts : []), data] };
        if (fin) { const msg = Buffer.concat(this.frag.parts); this.frag = null; this.#onMessage(startOp, msg); }
        continue;
      }
      return this.#fail(1002);
    }
  }
  #onMessage(op, msg) {
    if (op === 0x2) return; // browsers do not send GMTP data upstream in this reference (Feedback: see #118)
    try {
      const m = parseControl(msg.toString('utf8'));
      if (m.op === 'subscribe') this.gateway.core.subscribe(this, m.flowname);
      else if (m.op === 'unsubscribe') this.gateway.core.unsubscribe(this, m.flowname);
      else if (m.op === 'stats') this.control({ op: 'stats', ...this.gateway.core.snapshot() });
      else if (m.op === 'ping') this.control({ op: 'pong' });
      else this.control({ op: 'error', message: `unknown op ${m.op}` });
    } catch (e) {
      if (e instanceof GmtpError) this.control({ op: 'error', message: e.message }); else throw e;
    }
  }
}

/**
 * Start the reference gateway.
 * @param {{port?:number, host?:string, upstream:{host:string,port:number}, upstreamPort?:number, highWater?:number}} o
 */
export async function startGateway({ port = 8443, host = '127.0.0.1', upstream, upstreamPort = 0, highWater } = {}) {
  const udp = dgram.createSocket('udp4');
  let closing = false;
  await new Promise((res) => udp.bind(upstreamPort, host, res));
  const core = new GatewayCore({
    sendUpstream: (pkt) => { if (!closing) udp.send(pkt, upstream.port, upstream.host); },
    highWater,
  });
  udp.on('message', (msg) => core.onUpstreamPacket(new Uint8Array(msg)));

  const server = http.createServer((req, res) => {
    if (req.url === '/stats') { res.setHeader('content-type', 'application/json'); res.end(JSON.stringify(core.snapshot())); return; }
    res.statusCode = 426; res.end('GMTP WebSocket gateway: use the "gmtp.v1" subprotocol\n');
  });
  const gateway = { core, server, udp };
  server.on('upgrade', (req, socket) => {
    const key = req.headers['sec-websocket-key'];
    const protos = String(req.headers['sec-websocket-protocol'] ?? '').split(',').map((s) => s.trim());
    if (req.headers.upgrade?.toLowerCase() !== 'websocket' || !key || !protos.includes(SUBPROTOCOL)) {
      socket.end('HTTP/1.1 400 Bad Request\r\n\r\n'); return;
    }
    const accept = crypto.createHash('sha1').update(key + GUID).digest('base64');
    socket.write(`HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n` +
      `Sec-WebSocket-Accept: ${accept}\r\nSec-WebSocket-Protocol: ${SUBPROTOCOL}\r\n\r\n`);
    socket.setNoDelay(true);
    new WsSession(socket, gateway);
  });
  await new Promise((res) => server.listen(port, host, res));
  gateway.port = server.address().port;
  gateway.upstreamLocalPort = udp.address().port;
  gateway.close = () => new Promise((res) => { closing = true; udp.close(); server.closeAllConnections?.(); server.close(() => res()); });
  return gateway;
}

if (import.meta.url === `file://${process.argv[1]}`) {
  const [uhost = '127.0.0.1', uport = '5001'] = (process.env.UPSTREAM ?? '127.0.0.1:5001').split(':');
  const gw = await startGateway({
    port: Number(process.env.PORT ?? 8443), host: process.env.HOST ?? '127.0.0.1',
    upstream: { host: uhost, port: Number(uport) }, upstreamPort: Number(process.env.UPSTREAM_LOCAL_PORT ?? 0),
  });
  console.log(`gmtp ws gateway on ws://${process.env.HOST ?? '127.0.0.1'}:${gw.port}  upstream ${uhost}:${uport}  (stats: /stats)`);
}
