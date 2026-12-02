// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic GMTP source (stand-in for gmtpserversink / a relay) speaking the reference
// GMTP-over-UDP encapsulation (one GMTP packet per UDP datagram): waits for a REQUEST,
// then streams DATA packets carrying 7 x 188-byte MPEG-TS-shaped chunks until CLOSE.
import dgram from 'node:dgram';
import { buildPacket, parsePacket, PacketType, TS_PACKET_SIZE } from '../src/gmtp-wire.mjs';

export function makeTsChunk(counter, packets = 7) {
  const chunk = new Uint8Array(packets * TS_PACKET_SIZE).fill(0xff);
  for (let i = 0; i < packets; i++) {
    const o = i * TS_PACKET_SIZE;
    chunk[o] = 0x47; chunk[o + 1] = 0x01; chunk[o + 2] = 0x00; chunk[o + 3] = 0x10 | ((counter + i) & 0x0f);
  }
  return chunk;
}

export async function startSyntheticSource({ host = '127.0.0.1', port = 0, intervalMs = 5, maxPackets = Infinity } = {}) {
  const sock = dgram.createSocket('udp4');
  await new Promise((res) => sock.bind(port, host, res));
  const clients = new Map(); // "addr:port|flow" -> {timer, seq}
  const log = { requests: 0, closes: 0, sent: 0 };
  sock.on('message', (msg, rinfo) => {
    let p; try { p = parsePacket(new Uint8Array(msg)); } catch { return; }
    const key = `${rinfo.address}:${rinfo.port}|${p.flowHex}`;
    if (p.type === PacketType.REQUEST && !clients.has(key)) {
      log.requests++;
      const st = { seq: 0 };
      st.timer = setInterval(() => {
        if (st.seq >= maxPackets) { clearInterval(st.timer); return; }
        const pkt = buildPacket({ type: PacketType.DATA, flowname: p.flowname, seq: st.seq, tstamp: Date.now() >>> 0,
          sport: sock.address().port, dport: rinfo.port, payload: makeTsChunk(st.seq * 7), relay: 0 });
        sock.send(pkt, rinfo.port, rinfo.address); st.seq++; log.sent++;
      }, intervalMs);
      clients.set(key, st);
    } else if (p.type === PacketType.CLOSE && clients.has(key)) {
      log.closes++; clearInterval(clients.get(key).timer); clients.delete(key);
    }
  });
  return {
    sock, log, port: sock.address().port,
    close: () => { for (const c of clients.values()) clearInterval(c.timer); return new Promise((r) => sock.close(r)); },
  };
}

if (import.meta.url === `file://${process.argv[1]}`) {
  const s = await startSyntheticSource({ port: Number(process.env.PORT ?? 5001) });
  console.log(`synthetic GMTP source on udp://127.0.0.1:${s.port}`);
}
