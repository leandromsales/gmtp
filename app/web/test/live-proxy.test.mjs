// SPDX-License-Identifier: AGPL-3.0-only
// Verifies app/gstreamer/demo/run-live-proxy.sh: pipeline construction for every source kind (dry run,
// no network) and, when GStreamer + x264 are installed, a real synthetic ingest into a file sink whose
// MPEG-TS output must be valid and aligned to the 1316-byte GMTP chunk size.
import test from 'node:test';
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, readFileSync, statSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { isMpegTsChunk, TS_CHUNK_SIZE } from '../src/gmtp-wire.mjs';

const SCRIPT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '../../gstreamer/demo/run-live-proxy.sh');
const run = (env) => spawnSync('sh', [SCRIPT], { env: { PATH: process.env.PATH, ...env }, encoding: 'utf8', timeout: 60000 });
const dry = (env) => run({ DRY_RUN: '1', ...env });

test('dry-run pipelines per source kind end in gmtpserversink with 1316-byte chunks', () => {
  const cases = {
    synthetic: ['videotestsrc', 'x264enc', 'mpegtsmux name=mux alignment=7'],
    hls: ['souphttpsrc', 'hlsdemux', 'tsparse'],
    rtmp: ['rtmpsrc', 'flvdemux', 'mpegtsmux'],
    srt: ['srtsrc', 'tsparse'],
    rtsp: ['rtspsrc', 'rtph264depay'],
    uri: ['uridecodebin', 'x264enc'],
  };
  for (const [kind, parts] of Object.entries(cases)) {
    const r = dry({ SOURCE_KIND: kind, SOURCE_URL: 'http://example.invalid/live', FLOWNAME: 'ABCDEFGH12345678', PORT: '6000' });
    assert.equal(r.status, 0, `${kind}: ${r.stderr}`);
    for (const p of parts) assert.ok(r.stdout.includes(p), `${kind} missing ${p}\n${r.stdout}`);
    assert.match(r.stdout, /gmtpserversink port=6000 flowname=ABCDEFGH12345678 .*chunk-size=1316/, kind);
  }
});

test('argument validation', () => {
  assert.equal(dry({ SOURCE_KIND: 'hls' }).status, 2, 'URL required');
  assert.equal(dry({ SOURCE_KIND: 'bogus' }).status, 2);
  assert.equal(dry({ FLOWNAME: 'short' }).status, 2, 'flow name must be 16 chars');
  assert.equal(dry({ SINK_KIND: 'file' }).status, 2, 'OUT required for file sink');
  assert.equal(dry({ SINK_KIND: 'nope' }).status, 2);
});

const hasGst = spawnSync('sh', ['-c', 'gst-inspect-1.0 x264enc mpegtsmux voaacenc videotestsrc >/dev/null 2>&1']).status === 0;
test('synthetic ingest produces valid MPEG-TS aligned to the GMTP chunk size', { skip: !hasGst && 'GStreamer + x264enc/voaacenc not installed' }, () => {
  const dir = mkdtempSync(path.join(tmpdir(), 'gmtp-proxy-'));
  try {
    const out = path.join(dir, 'out.ts');
    const r = run({ SOURCE_KIND: 'synthetic', SINK_KIND: 'file', OUT: out, DURATION: '2', RETRY: '0', WIDTH: '320', HEIGHT: '180', FPS: '15' });
    assert.equal(r.status, 0, r.stderr + r.stdout);
    const buf = readFileSync(out);
    assert.ok(statSync(out).size >= 20 * TS_CHUNK_SIZE, `too small: ${buf.length}`);
    assert.equal(buf.length % TS_CHUNK_SIZE, 0, 'output must be a whole number of 1316-byte GMTP chunks');
    for (let off = 0; off < buf.length; off += TS_CHUNK_SIZE) assert.ok(isMpegTsChunk(buf.subarray(off, off + TS_CHUNK_SIZE)), `bad chunk at ${off}`);
    const pids = new Set(); for (let i = 0; i < buf.length; i += 188) pids.add(((buf[i + 1] & 0x1f) << 8) | buf[i + 2]);
    assert.ok(pids.has(0), 'PAT (PID 0) present'); assert.ok(pids.size >= 4, 'PAT, PMT, video and audio PIDs present');
    const probe = spawnSync('ffprobe', ['-v', 'error', '-show_entries', 'stream=codec_name', '-of', 'csv=p=0', out], { encoding: 'utf8' });
    if (probe.status === 0) assert.match(probe.stdout, /h264/), assert.match(probe.stdout, /aac/);
  } finally { rmSync(dir, { recursive: true, force: true }); }
});
