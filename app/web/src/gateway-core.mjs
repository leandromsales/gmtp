// SPDX-License-Identifier: AGPL-3.0-only
// Transport-independent edge-gateway core: one upstream GMTP flow per flow name,
// local fan-out to any number of browser sessions (WebSocket / WebTransport / WebRTC).
// The production gateway (#116, #117, #118) shares this logic via the relay daemon (#65).
import { buildPacket, parsePacket, PacketType, flowNameFromHex, GmtpError } from './gmtp-wire.mjs';

/**
 * A session is any object with:
 *   send(bytes: Uint8Array): void        deliver one GMTP packet
 *   control(msg: object): void           deliver a JSON control message
 *   backlog(): number                    bytes queued but not yet written (slow-consumer check)
 */
export class GatewayCore {
  /**
   * @param {object} o
   * @param {(pkt: Uint8Array) => void} o.sendUpstream  sends one GMTP packet toward the server/relay
   * @param {number} [o.highWater]  max per-session backlog in bytes before Data packets are dropped
   */
  constructor({ sendUpstream, highWater = 1 << 20 }) {
    this.sendUpstream = sendUpstream;
    this.highWater = highWater;
    this.flows = new Map();    // flowHex -> { sessions:Set, upstreamOpens, packets, bytes, lastSeq }
    this.subs = new Map();     // session -> Set<flowHex>
    this.stats = { upstreamOpens: 0, upstreamCloses: 0, packetsIn: 0, packetsOut: 0, dropsSlow: 0, badPackets: 0 };
  }

  subscribe(session, flowHex) {
    flowHex = flowHex.toLowerCase();
    let f = this.flows.get(flowHex);
    let upstream = 'shared';
    if (!f) {
      f = { sessions: new Set(), upstreamOpens: 0, packets: 0, bytes: 0 };
      this.flows.set(flowHex, f);
    }
    if (f.sessions.size === 0) {
      upstream = 'opened';
      f.upstreamOpens++; this.stats.upstreamOpens++;
      this.sendUpstream(buildPacket({ type: PacketType.REQUEST, flowname: flowHex }));
    }
    f.sessions.add(session);
    if (!this.subs.has(session)) this.subs.set(session, new Set());
    this.subs.get(session).add(flowHex);
    session.control({ op: 'subscribed', flowname: flowHex, viewers: f.sessions.size, upstream });
    return upstream;
  }

  unsubscribe(session, flowHex) {
    flowHex = flowHex.toLowerCase();
    const f = this.flows.get(flowHex);
    if (!f || !f.sessions.delete(session)) return;
    this.subs.get(session)?.delete(flowHex);
    if (f.sessions.size === 0) {
      this.stats.upstreamCloses++;
      this.sendUpstream(buildPacket({ type: PacketType.CLOSE, flowname: flowHex }));
    } else {
      for (const s of f.sessions) s.control({ op: 'viewers', flowname: flowHex, viewers: f.sessions.size });
    }
  }

  removeSession(session) {
    for (const flowHex of [...(this.subs.get(session) ?? [])]) this.unsubscribe(session, flowHex);
    this.subs.delete(session);
  }

  /** A packet arrived from upstream: validate and fan out to every subscribed session. */
  onUpstreamPacket(bytes) {
    let p;
    try { p = parsePacket(bytes); } catch (e) {
      if (e instanceof GmtpError) { this.stats.badPackets++; return; }
      throw e;
    }
    this.stats.packetsIn++;
    const f = this.flows.get(p.flowHex);
    if (!f) return;
    f.packets++; f.bytes += bytes.length;
    const isData = p.type === PacketType.DATA || p.type === PacketType.DATAACK;
    for (const s of f.sessions) {
      if (isData && s.backlog() > this.highWater) { this.stats.dropsSlow++; continue; } // live: drop, never buffer unboundedly
      s.send(bytes); this.stats.packetsOut++;
    }
  }

  snapshot() {
    return {
      ...this.stats,
      flows: Object.fromEntries([...this.flows].map(([k, f]) => [k, {
        viewers: f.sessions.size, upstreamOpens: f.upstreamOpens, packets: f.packets, bytes: f.bytes,
      }])),
    };
  }
}

export { flowNameFromHex };
