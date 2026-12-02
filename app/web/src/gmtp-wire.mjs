// SPDX-License-Identifier: AGPL-3.0-only
// GMTP wire-format reference codec for the browser track (docs/web-browser-gmtp.md).
//
// Fixed header, 32 bytes, network byte order, most significant bit first:
//   word 0: Ver(2) Type(5) HdrLen(11) ServerRTT(12) P(1) R(1)
//   sport(16) dport(16) | seq(32) | transm_r(32) | flowname(16 bytes)
// HdrLen is the full header length in bytes (fixed part + per-type variable part).
// A DATA packet has a 4-byte timestamp, so HdrLen = 36 and the payload follows.
//
// This module is the oracle for the future WASM codec (#115); it must stay
// byte-identical to the C core (golden vectors, #67).

export const GMTP_VERSION = 1;
export const GMTP_FIXED_HDR_LEN = 32;
export const GMTP_FLOWNAME_LEN = 16;
export const GMTP_MAX_HDR_LEN = 2047; // 11 bits

export const PacketType = Object.freeze({
  REQUEST: 0, REQUESTNOTIFY: 1, RESPONSE: 2, REGISTER: 3, REGISTER_REPLY: 4,
  ROUTE_NOTIFY: 5, RELAYQUERY: 6, RELAYQUERY_REPLY: 7, DATA: 8, ACK: 9,
  DATAACK: 10, MEDIADESC: 11, DATAPULL_REQUEST: 12, DATAPULL_RESPONSE: 13,
  ELECT_REQUEST: 14, ELECT_RESPONSE: 15, CLOSE: 16, RESET: 17, FEEDBACK: 18,
  DELEGATE: 19, DELEGATE_REPLY: 20,
});
const TYPE_NAMES = Object.fromEntries(Object.entries(PacketType).map(([k, v]) => [v, k]));
export const packetTypeName = (t) => TYPE_NAMES[t] ?? `UNKNOWN(${t})`;

// Per-type variable header length that this reference codec understands.
const VAR_LEN = { [PacketType.DATA]: 4, [PacketType.ACK]: 4, [PacketType.DATAACK]: 8 };

export class GmtpError extends Error {
  constructor(message) { super(message); this.name = 'GmtpError'; }
}

const u8 = (b) => (b instanceof Uint8Array ? b : new Uint8Array(b));

/** 16 ASCII characters (as used by `gmtpserversink flowname=`) -> 16 bytes. */
export function flowNameFromAscii(s) {
  if (typeof s !== 'string' || s.length !== GMTP_FLOWNAME_LEN || /[^\x20-\x7e]/.test(s)) {
    throw new GmtpError('flow name must be exactly 16 printable ASCII characters');
  }
  return Uint8Array.from(s, (c) => c.charCodeAt(0));
}

export function flowNameToHex(bytes) {
  const b = u8(bytes);
  if (b.length !== GMTP_FLOWNAME_LEN) throw new GmtpError('flow name must be 16 bytes');
  return Array.from(b, (x) => x.toString(16).padStart(2, '0')).join('');
}

export function flowNameFromHex(hex) {
  if (typeof hex !== 'string' || !/^[0-9a-fA-F]{32}$/.test(hex)) {
    throw new GmtpError('flow name hex must be 32 hexadecimal characters');
  }
  return Uint8Array.from(hex.match(/../g), (h) => parseInt(h, 16));
}

/** Build a packet. `extra` is the per-type variable header, `payload` the body. */
export function buildPacket({
  type, flowname, sport = 0, dport = 0, seq = 0, transmRate = 0, serverRtt = 0,
  pull = 0, relay = 0, tstamp = 0, origTstamp = 0, extra = null, payload = null, version = GMTP_VERSION,
}) {
  if (!Number.isInteger(type) || type < 0 || type > 31) throw new GmtpError('bad type');
  const fn = flowname instanceof Uint8Array ? flowname : flowNameFromHex(flowname);
  if (fn.length !== GMTP_FLOWNAME_LEN) throw new GmtpError('flow name must be 16 bytes');
  if (serverRtt < 0 || serverRtt > 0xfff) throw new GmtpError('server RTT out of range');
  let varPart = extra ? u8(extra) : new Uint8Array(0);
  const dv4 = (a, b) => {
    const v = new Uint8Array(b ? 8 : 4); const d = new DataView(v.buffer);
    d.setUint32(0, a >>> 0); if (b !== undefined) d.setUint32(4, b >>> 0); return v;
  };
  if (!extra) {
    if (type === PacketType.DATA) varPart = dv4(tstamp);
    else if (type === PacketType.ACK) varPart = dv4(origTstamp);
    else if (type === PacketType.DATAACK) varPart = dv4(tstamp, origTstamp);
  }
  const body = payload ? u8(payload) : new Uint8Array(0);
  const hdrlen = GMTP_FIXED_HDR_LEN + varPart.length;
  if (hdrlen > GMTP_MAX_HDR_LEN) throw new GmtpError('header too long');
  const out = new Uint8Array(hdrlen + body.length);
  const dv = new DataView(out.buffer);
  dv.setUint32(0, (((version & 3) << 30) | ((type & 31) << 25) | (hdrlen << 14) | (serverRtt << 2) |
    ((pull & 1) << 1) | (relay & 1)) >>> 0);
  dv.setUint16(4, sport); dv.setUint16(6, dport);
  dv.setUint32(8, seq >>> 0); dv.setUint32(12, transmRate >>> 0);
  out.set(fn, 16);
  out.set(varPart, GMTP_FIXED_HDR_LEN);
  out.set(body, hdrlen);
  return out;
}

/** Parse a packet. Throws GmtpError on any malformed input (never anything else). */
export function parsePacket(input) {
  const buf = u8(input);
  if (buf.length < GMTP_FIXED_HDR_LEN) throw new GmtpError('packet shorter than fixed header');
  const dv = new DataView(buf.buffer, buf.byteOffset, buf.byteLength);
  const w = dv.getUint32(0);
  const version = w >>> 30;
  const type = (w >>> 25) & 31;
  const hdrlen = (w >>> 14) & 0x7ff;
  const serverRtt = (w >>> 2) & 0xfff;
  const pull = (w >>> 1) & 1;
  const relay = w & 1;
  if (version !== GMTP_VERSION) throw new GmtpError(`unsupported version ${version}`);
  if (hdrlen < GMTP_FIXED_HDR_LEN) throw new GmtpError('header length below fixed header size');
  if (hdrlen > buf.length) throw new GmtpError('header length exceeds packet size');
  const need = VAR_LEN[type];
  if (need !== undefined && hdrlen - GMTP_FIXED_HDR_LEN < need) throw new GmtpError('variable header truncated');
  const pkt = {
    version, type, typeName: packetTypeName(type), hdrlen, serverRtt, pull, relay,
    sport: dv.getUint16(4), dport: dv.getUint16(6), seq: dv.getUint32(8), transmRate: dv.getUint32(12),
    flowname: buf.slice(16, 32), flowHex: flowNameToHex(buf.subarray(16, 32)),
    extra: buf.slice(GMTP_FIXED_HDR_LEN, hdrlen), payload: buf.subarray(hdrlen),
  };
  if (type === PacketType.DATA) pkt.tstamp = dv.getUint32(GMTP_FIXED_HDR_LEN);
  if (type === PacketType.ACK) pkt.origTstamp = dv.getUint32(GMTP_FIXED_HDR_LEN);
  if (type === PacketType.DATAACK) {
    pkt.tstamp = dv.getUint32(GMTP_FIXED_HDR_LEN);
    pkt.origTstamp = dv.getUint32(GMTP_FIXED_HDR_LEN + 4);
  }
  return pkt;
}

/** Peek only the flow name (hex) and type without full validation cost. */
export function peekFlow(input) {
  const p = parsePacket(input);
  return { type: p.type, flowHex: p.flowHex };
}

// ---- length-prefixed framing for byte-stream transports (u16 BE length + packet) ----

export function frameLengthPrefixed(packet) {
  const p = u8(packet);
  if (p.length > 0xffff) throw new GmtpError('packet too large for u16 length prefix');
  const out = new Uint8Array(2 + p.length);
  new DataView(out.buffer).setUint16(0, p.length);
  out.set(p, 2);
  return out;
}

export class LengthPrefixedDecoder {
  #buf = new Uint8Array(0);
  /** Push bytes; returns the list of complete packets now available. */
  push(chunk) {
    const c = u8(chunk);
    const merged = new Uint8Array(this.#buf.length + c.length);
    merged.set(this.#buf); merged.set(c, this.#buf.length);
    const out = [];
    let off = 0;
    while (merged.length - off >= 2) {
      const len = (merged[off] << 8) | merged[off + 1];
      if (merged.length - off - 2 < len) break;
      out.push(merged.slice(off + 2, off + 2 + len));
      off += 2 + len;
    }
    this.#buf = merged.slice(off);
    return out;
  }
  get pending() { return this.#buf.length; }
}

// ---- MPEG-TS helpers (the demo payload is 7 x 188-byte TS packets = 1316 B) ----

export const TS_PACKET_SIZE = 188;
export const TS_CHUNK_SIZE = 7 * TS_PACKET_SIZE;

/** True when `payload` is a whole number of TS packets, each starting with sync byte 0x47. */
export function isMpegTsChunk(payload) {
  const p = u8(payload);
  if (p.length === 0 || p.length % TS_PACKET_SIZE !== 0) return false;
  for (let i = 0; i < p.length; i += TS_PACKET_SIZE) if (p[i] !== 0x47) return false;
  return true;
}

/** Gateway control messages (JSON): validate and normalise. */
export function parseControl(text) {
  let m;
  try { m = JSON.parse(text); } catch { throw new GmtpError('control message is not valid JSON'); }
  if (!m || typeof m !== 'object' || typeof m.op !== 'string') throw new GmtpError('control message needs an "op"');
  if ((m.op === 'subscribe' || m.op === 'unsubscribe') && !/^[0-9a-fA-F]{32}$/.test(m.flowname ?? '')) {
    throw new GmtpError('"flowname" must be 32 hex characters');
  }
  if (m.flowname) m.flowname = m.flowname.toLowerCase();
  return m;
}
