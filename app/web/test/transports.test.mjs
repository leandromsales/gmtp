// SPDX-License-Identifier: AGPL-3.0-only
// Browser transports against mocks of the platform APIs (WebTransport, RTCPeerConnection, UDPSocket).
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { WebTransportTransport } from '../src/transports/webtransport.mjs';
import { RtcDataChannelTransport, DATA_CHANNEL_OPTIONS } from '../src/transports/webrtc.mjs';
import { DirectSocketsTransport } from '../src/transports/directsockets.mjs';
import { selectTransportOrder } from '../src/transports/index.mjs';
import { buildPacket, parsePacket, PacketType } from '../src/gmtp-wire.mjs';

const FLOW = '31323334353637383132333435363738';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const pkt = (seq) => buildPacket({ type: PacketType.DATA, flowname: FLOW, seq, payload: [seq] });

function streamPair() { // a controllable ReadableStream
  let ctrl; const readable = new ReadableStream({ start: (c) => { ctrl = c; } }); return { readable, push: (v) => ctrl.enqueue(v), end: () => ctrl.close() };
}

test('WebTransport: datagrams -> packets, control over the bidi stream (ndjson)', async () => {
  const dg = streamPair(), ctlIn = streamPair(); const written = [];
  class MockWT {
    constructor(url, opts) { MockWT.last = { url, opts }; this.ready = Promise.resolve(); this.closed = new Promise(() => {}); this.datagrams = { readable: dg.readable, maxDatagramSize: 1200 }; }
    async createBidirectionalStream() { return { readable: ctlIn.readable, writable: new WritableStream({ write: (c) => written.push(new TextDecoder().decode(c)) }) }; }
    close() {}
  }
  const t = new WebTransportTransport('https://gw/gmtp', { serverCertificateHashes: [new Uint8Array(32)], WebTransportImpl: MockWT });
  const got = [], ctl = []; t.onPacket = (b) => got.push(parsePacket(b).seq); t.onControl = (m) => ctl.push(m);
  await t.open();
  assert.equal(MockWT.last.opts.serverCertificateHashes[0].algorithm, 'sha-256');
  assert.equal(t.maxDatagramSize, 1200);
  await t.subscribe(FLOW);
  assert.deepEqual(JSON.parse(written[0]), { op: 'subscribe', flowname: FLOW }); assert.ok(written[0].endsWith('\n'));
  dg.push(pkt(1)); dg.push(pkt(2));
  ctlIn.push(new TextEncoder().encode('{"op":"subscribed","viewers":1}\n{"op":"vie')); ctlIn.push(new TextEncoder().encode('wers","viewers":2}\n'));
  await sleep(20);
  assert.deepEqual(got, [1, 2]); assert.deepEqual(ctl.map((m) => m.op), ['subscribed', 'viewers']);
});

test('WebRTC: unordered, maxRetransmits=0 data channel + reliable control channel + HTTP signaling', async () => {
  const chans = {};
  class MockPC {
    createDataChannel(label, opts) { const ch = { label, opts, sent: [], send(x) { this.sent.push(x); }, close() {} }; chans[label] = ch; setTimeout(() => ch.onopen?.(), 0); return ch; }
    async createOffer() { return { type: 'offer', sdp: 'v=0 offer' }; }
    async setLocalDescription(d) { this.localDescription = d; }
    async setRemoteDescription(d) { this.remote = d; }
    close() {}
  }
  let posted;
  const fetchImpl = async (url, init) => { posted = { url, body: JSON.parse(init.body) }; return { ok: true, json: async () => ({ type: 'answer', sdp: 'v=0 answer' }) }; };
  const t = new RtcDataChannelTransport('https://gw/gmtp/rtc/offer', { RTCPeerConnectionImpl: MockPC, fetchImpl });
  const got = []; t.onPacket = (b) => got.push(parsePacket(b).seq);
  await t.open();
  assert.deepEqual(chans['gmtp-data'].opts, { ordered: false, maxRetransmits: 0 }); assert.deepEqual(DATA_CHANNEL_OPTIONS, { ordered: false, maxRetransmits: 0 });
  assert.equal(chans['gmtp-ctl'].opts, undefined, 'control channel is reliable (default options)');
  assert.equal(posted.body.type, 'offer'); assert.equal(t.pc.remote.type, 'answer');
  t.subscribe(FLOW); assert.deepEqual(JSON.parse(chans['gmtp-ctl'].sent[0]), { op: 'subscribe', flowname: FLOW });
  const b = pkt(9); chans['gmtp-data'].onmessage({ data: b.buffer.slice(b.byteOffset, b.byteOffset + b.byteLength) });
  assert.deepEqual(got, [9]);
  const bad = new RtcDataChannelTransport('x', { RTCPeerConnectionImpl: MockPC, fetchImpl: async () => ({ ok: false, status: 503 }) });
  await assert.rejects(bad.open(), /503/);
});

test('Direct Sockets: bound UDP socket, multicast join, REQUEST/CLOSE to server, data from multicast', async () => {
  const rd = streamPair(); const writes = []; const joined = []; let ctorOpts;
  class MockUDP {
    constructor(o) { ctorOpts = o; this.opened = Promise.resolve({ readable: rd.readable, writable: new WritableStream({ write: (m) => writes.push(m) }),
      multicastController: { joinGroup: async (g) => joined.push(g), leaveGroup: async (g) => joined.push('-' + g) } }); }
    async close() { MockUDP.closed = true; }
  }
  const t = new DirectSocketsTransport({ serverAddress: '192.168.0.10', serverPort: 5001, multicastGroup: '239.255.0.100', localPort: 5001, UDPSocketImpl: MockUDP });
  const got = []; t.onPacket = (b) => got.push(parsePacket(b).seq);
  await t.open();
  assert.equal(ctorOpts.multicastAllowAddressSharing, true); assert.deepEqual(joined, ['239.255.0.100']);
  await t.subscribe(FLOW);
  const req = parsePacket(writes[0].data); assert.equal(req.type, PacketType.REQUEST); assert.equal(writes[0].remoteAddress, '192.168.0.10'); assert.equal(writes[0].remotePort, 5001);
  rd.push({ data: pkt(5).buffer, remoteAddress: '239.255.0.100' }); await sleep(10);
  assert.deepEqual(got, [5]);
  await t.unsubscribe(FLOW); assert.equal(parsePacket(writes[1].data).type, PacketType.CLOSE);
  await t.close(); assert.ok(MockUDP.closed); assert.deepEqual(joined.at(-1), '-239.255.0.100');
  await assert.rejects(new DirectSocketsTransport({ serverAddress: 'x', serverPort: 1, UDPSocketImpl: null }).open(), /Isolated Web App/);
});

test('Direct Sockets without the multicast permission explains what to add', async () => {
  class NoMc { constructor() { this.opened = Promise.resolve({ readable: new ReadableStream(), writable: new WritableStream() }); } }
  await assert.rejects(new DirectSocketsTransport({ serverAddress: 'x', serverPort: 1, multicastGroup: '239.1.1.1', UDPSocketImpl: NoMc }).open(), /direct-sockets-multicast/);
});

test('transport preference order', () => {
  assert.deepEqual(selectTransportOrder({ UDPSocket() {}, WebTransport() {}, RTCPeerConnection() {}, WebSocket() {} }), ['direct-sockets', 'webtransport', 'webrtc', 'websocket']);
  assert.deepEqual(selectTransportOrder({ WebSocket() {} }), ['websocket']);
  assert.deepEqual(selectTransportOrder({}), []);
});

test('IWA manifest declares the exact Direct Sockets permission policies', () => {
  const m = JSON.parse(readFileSync(new URL('../examples/iwa/manifest.webmanifest', import.meta.url), 'utf8'));
  for (const k of ['direct-sockets', 'direct-sockets-private', 'direct-sockets-multicast', 'cross-origin-isolated']) assert.deepEqual(m.permissions_policy[k], ['self'], k);
  assert.ok(m.start_url && m.name && m.version);
  for (const c of ['gateway.webtransport.toml', 'gateway.webrtc.toml']) { const f = c.includes('webtransport') ? 'webtransport/' : 'webrtc/'; assert.ok(readFileSync(new URL(`../examples/${f}${c}`, import.meta.url), 'utf8').includes('[gateway]')); }
});
