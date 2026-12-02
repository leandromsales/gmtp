// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import {
  buildPacket, parsePacket, PacketType, GmtpError, flowNameFromAscii, flowNameToHex, flowNameFromHex,
  frameLengthPrefixed, LengthPrefixedDecoder, isMpegTsChunk, parseControl, GMTP_FIXED_HDR_LEN, TS_CHUNK_SIZE,
} from '../src/gmtp-wire.mjs';

const FLOW = flowNameFromAscii('1234567812345678');
const hex = (b) => Buffer.from(b).toString('hex');

test('golden vector: DATA packet layout (V=1 T=8 HL=36 RTT=0x123 R=1)', () => {
  const p = buildPacket({ type: PacketType.DATA, flowname: FLOW, serverRtt: 0x123, relay: 1, seq: 7, sport: 5001,
    dport: 5002, transmRate: 1000, tstamp: 99, payload: [1, 2, 3] });
  assert.equal(hex(p), '5009048d1389138a00000007000003e83132333435363738313233343536373800000063010203');
  assert.equal(p.length, 36 + 3);
});

test('round trip for every packet type', () => {
  for (const [name, type] of Object.entries(PacketType)) {
    const p = buildPacket({ type, flowname: FLOW, seq: 0xffffff00 + type, transmRate: 123456, pull: 1, serverRtt: 4095,
      tstamp: 11, origTstamp: 22, payload: new Uint8Array([type, 9]) });
    const q = parsePacket(p);
    assert.equal(q.type, type, name);
    assert.equal(q.seq, 0xffffff00 + type);
    assert.equal(q.pull, 1); assert.equal(q.relay, 0); assert.equal(q.serverRtt, 4095);
    assert.equal(q.flowHex, flowNameToHex(FLOW));
    assert.deepEqual([...q.payload], [type, 9]);
    assert.equal(q.hdrlen, p.length - 2);
  }
});

test('DATA / ACK / DATAACK timestamps', () => {
  assert.equal(parsePacket(buildPacket({ type: PacketType.DATA, flowname: FLOW, tstamp: 0xdeadbeef })).tstamp, 0xdeadbeef);
  assert.equal(parsePacket(buildPacket({ type: PacketType.ACK, flowname: FLOW, origTstamp: 5 })).origTstamp, 5);
  const da = parsePacket(buildPacket({ type: PacketType.DATAACK, flowname: FLOW, tstamp: 1, origTstamp: 2 }));
  assert.deepEqual([da.tstamp, da.origTstamp, da.hdrlen], [1, 2, 40]);
});

test('malformed input is rejected with GmtpError only', () => {
  const good = buildPacket({ type: PacketType.DATA, flowname: FLOW, payload: [1] });
  assert.throws(() => parsePacket(good.subarray(0, 31)), GmtpError);
  const badVer = good.slice(); badVer[0] = (badVer[0] & 0x3f) | 0x80;
  assert.throws(() => parsePacket(badVer), /version/);
  const shortHl = good.slice(); shortHl[1] = 0; shortHl[2] = 0; // hdrlen field cleared
  assert.throws(() => parsePacket(shortHl), /below fixed/);
  assert.throws(() => parsePacket(good.subarray(0, 35)), GmtpError); // hdrlen 36 > 35
  assert.throws(() => buildPacket({ type: 99, flowname: FLOW }), GmtpError);
  assert.throws(() => buildPacket({ type: 0, flowname: new Uint8Array(3) }), GmtpError);
});

test('fuzz: random bytes never throw anything but GmtpError', () => {
  let seed = 12345; const rnd = () => (seed = (seed * 1103515245 + 12345) >>> 0) / 2 ** 32;
  let parsed = 0;
  for (let i = 0; i < 20000; i++) {
    const len = Math.floor(rnd() * 80);
    const b = new Uint8Array(len).map(() => Math.floor(rnd() * 256));
    if (len > 0 && rnd() < 0.5) b[0] = (b[0] & 0x3f) | 0x40; // force version 1 half the time
    try { parsePacket(b); parsed++; } catch (e) { assert.ok(e instanceof GmtpError, String(e)); }
  }
  assert.ok(parsed >= 0);
});

test('flow name helpers', () => {
  assert.equal(flowNameToHex(FLOW), '31323334353637383132333435363738');
  assert.deepEqual(flowNameFromHex('31323334353637383132333435363738'), FLOW);
  assert.throws(() => flowNameFromAscii('short'), GmtpError);
  assert.throws(() => flowNameFromHex('zz'), GmtpError);
});

test('length-prefixed framing across arbitrary chunk boundaries', () => {
  const pkts = [1, 2, 3].map((i) => buildPacket({ type: PacketType.DATA, flowname: FLOW, seq: i, payload: new Uint8Array(i * 100) }));
  const stream = Buffer.concat(pkts.map((p) => Buffer.from(frameLengthPrefixed(p))));
  for (const step of [1, 7, 100, stream.length]) {
    const dec = new LengthPrefixedDecoder(); const got = [];
    for (let i = 0; i < stream.length; i += step) got.push(...dec.push(stream.subarray(i, i + step)));
    assert.equal(got.length, 3, `step ${step}`);
    got.forEach((g, i) => assert.deepEqual(Buffer.from(g), Buffer.from(pkts[i])));
    assert.equal(dec.pending, 0);
  }
});

test('MPEG-TS chunk check (7 x 188 = 1316)', () => {
  const ok = new Uint8Array(TS_CHUNK_SIZE); for (let i = 0; i < 7; i++) ok[i * 188] = 0x47;
  assert.equal(TS_CHUNK_SIZE, 1316); assert.ok(isMpegTsChunk(ok));
  ok[188] = 0; assert.ok(!isMpegTsChunk(ok)); assert.ok(!isMpegTsChunk(new Uint8Array(100)));
});

test('control messages', () => {
  assert.deepEqual(parseControl('{"op":"subscribe","flowname":"' + 'AB'.repeat(16) + '"}').flowname, 'ab'.repeat(16));
  assert.throws(() => parseControl('nope'), GmtpError);
  assert.throws(() => parseControl('{"op":"subscribe","flowname":"x"}'), GmtpError);
  assert.equal(GMTP_FIXED_HDR_LEN, 32);
});
