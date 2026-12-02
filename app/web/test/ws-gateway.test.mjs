// SPDX-License-Identifier: AGPL-3.0-only
// End-to-end: synthetic GMTP source (UDP) -> WebSocket edge gateway -> N WebSocket clients.
import test from 'node:test';
import assert from 'node:assert/strict';
import { startGateway } from '../src/ws-server.mjs';
import { startSyntheticSource } from '../examples/synthetic-source.mjs';
import { WebSocketTransport } from '../src/transports/websocket.mjs';
import { GatewayCore } from '../src/gateway-core.mjs';
import { parsePacket, isMpegTsChunk, PacketType, buildPacket, flowNameFromAscii } from '../src/gmtp-wire.mjs';

const FLOW = '31323334353637383132333435363738';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
async function until(fn, ms = 3000) { const t0 = Date.now(); while (!fn()) { if (Date.now() - t0 > ms) throw new Error('timeout'); await sleep(10); } }

async function rig() {
  const source = await startSyntheticSource({ intervalMs: 3, maxPackets: 200 });
  const gw = await startGateway({ port: 0, upstream: { host: '127.0.0.1', port: source.port } });
  const client = async () => {
    const t = new WebSocketTransport(`ws://127.0.0.1:${gw.port}/`); const got = { pkts: [], ctl: [] };
    t.onPacket = (b) => got.pkts.push(parsePacket(b)); t.onControl = (m) => got.ctl.push(m);
    await t.open(); return { t, got };
  };
  return { source, gw, client, stop: async () => { await gw.close(); await source.close(); } };
}

test('one client receives an intact in-order TS stream through the gateway', async () => {
  const { source, gw, client, stop } = await rig();
  try {
    const a = await client(); a.t.subscribe(FLOW);
    await until(() => a.got.pkts.length >= 50);
    assert.equal(a.got.ctl[0].op, 'subscribed'); assert.equal(a.got.ctl[0].upstream, 'opened');
    assert.ok(a.got.pkts.every((p) => p.type === PacketType.DATA && p.flowHex === FLOW && isMpegTsChunk(p.payload) && p.payload.length === 1316));
    const seqs = a.got.pkts.map((p) => p.seq);
    assert.deepEqual(seqs, seqs.map((_, i) => seqs[0] + i), 'sequence must be contiguous on loopback');
    assert.equal(source.log.requests, 1);
    a.t.close();
  } finally { await stop(); }
});

test('N tabs, ONE upstream flow: fan-out is local to the gateway', async () => {
  const { source, gw, client, stop } = await rig();
  try {
    const tabs = [await client(), await client(), await client()];
    tabs.forEach((c) => c.t.subscribe(FLOW));
    await until(() => tabs.every((c) => c.got.pkts.length >= 40));
    assert.equal(source.log.requests, 1, 'the source saw exactly one GMTP Request');
    assert.equal(gw.core.snapshot().flows[FLOW].upstreamOpens, 1);
    assert.deepEqual(tabs.map((c) => c.got.ctl.find((m) => m.op === 'subscribed').upstream), ['opened', 'shared', 'shared']);
    // every tab sees the same packets (compare the overlapping sequence range)
    const lo = Math.max(...tabs.map((c) => c.got.pkts[0].seq)), hi = Math.min(...tabs.map((c) => c.got.pkts.at(-1).seq));
    const slice = (c) => c.got.pkts.filter((p) => p.seq >= lo && p.seq <= hi).map((p) => p.seq + ':' + Buffer.from(p.payload).toString('hex').slice(0, 16));
    assert.deepEqual(slice(tabs[1]), slice(tabs[0])); assert.deepEqual(slice(tabs[2]), slice(tabs[0]));
    // upstream is closed only after the LAST viewer leaves
    tabs[0].t.close(); tabs[1].t.close(); await sleep(80);
    assert.equal(source.log.closes, 0);
    tabs[2].t.close(); await until(() => source.log.closes === 1);
  } finally { await stop(); }
});

test('control errors and stats endpoint', async () => {
  const { gw, client, stop } = await rig();
  try {
    const a = await client();
    a.t.sendControl({ op: 'subscribe', flowname: 'bad' });
    a.t.sendControl({ op: 'nope' });
    a.t.requestStats();
    await until(() => a.got.ctl.length >= 3);
    assert.equal(a.got.ctl[0].op, 'error'); assert.equal(a.got.ctl[1].op, 'error'); assert.equal(a.got.ctl[2].op, 'stats');
    const r = await fetch(`http://127.0.0.1:${gw.port}/stats`); assert.equal((await r.json()).upstreamOpens, 0);
    a.t.close();
  } finally { await stop(); }
});

test('slow consumers lose Data packets (bounded memory); control still delivered', () => {
  const sent = []; const core = new GatewayCore({ sendUpstream: () => {}, highWater: 100 });
  const mk = (backlog) => ({ got: [], send(b) { this.got.push(b); }, control() {}, backlog: () => backlog });
  const fast = mk(0), slow = mk(1000);
  core.subscribe(fast, FLOW); core.subscribe(slow, FLOW);
  const data = buildPacket({ type: PacketType.DATA, flowname: FLOW, payload: [1] });
  const fb = buildPacket({ type: PacketType.FEEDBACK, flowname: FLOW, extra: new Uint8Array(8) });
  core.onUpstreamPacket(data); core.onUpstreamPacket(fb);
  assert.equal(fast.got.length, 2); assert.equal(slow.got.length, 1, 'only the non-Data packet reaches the slow consumer');
  assert.equal(core.snapshot().dropsSlow, 1);
  void sent;
});

test('garbage from upstream is counted and ignored', () => {
  const core = new GatewayCore({ sendUpstream: () => {} });
  core.onUpstreamPacket(new Uint8Array([1, 2, 3]));
  assert.equal(core.snapshot().badPackets, 1);
  void flowNameFromAscii;
});
