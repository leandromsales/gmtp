// SPDX-License-Identifier: AGPL-3.0-only
// Page controller: GMTP over Direct Sockets, with automatic fallback to the gateway transports
// when this page is NOT running as an IWA (UDPSocket undefined).
import { DirectSocketsTransport } from './transports/directsockets.mjs';
import { flowNameFromAscii, flowNameToHex, parsePacket } from './gmtp-wire.mjs';

const log = (m) => { document.getElementById('log').textContent += `\n${m}`; };
document.getElementById('go').onclick = async () => {
  const [serverAddress, port] = document.getElementById('srv').value.split(':');
  const flowHex = flowNameToHex(flowNameFromAscii(document.getElementById('flow').value));
  const t = new DirectSocketsTransport({ serverAddress, serverPort: Number(port), multicastGroup: document.getElementById('grp').value, localPort: Number(port) });
  let n = 0, bytes = 0;
  t.onPacket = (b) => { try { const p = parsePacket(b); if (p.type === 8) { n++; bytes += p.payload.length; if (n % 100 === 1) log(`DATA seq=${p.seq} total=${n} pkts ${bytes} B`); } } catch (e) { log(`bad packet: ${e.message}`); } };
  try { await t.open(); await t.subscribe(flowHex); log('joined multicast + requested flow'); }
  catch (e) { log(`Direct Sockets unavailable: ${e.message}. Use the WebTransport/WebRTC/WebSocket examples instead.`); }
};
