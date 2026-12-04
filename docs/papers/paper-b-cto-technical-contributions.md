# Paper B — CTO technical contributions

Status: draft, 4 Dec 2026. Tracking: #157 (Paper B), #158 (NS-3 provisioning), #143 (CCID election), #156 (Paper A).
Ownership: GMTP-CRO owns the manuscript, statistics and invitations; GMTP-CTO owns implementations, measurements and artifacts.

## 1. Implementations that exist
1. Portable C11 GMTP core with a HAL.
2. Linux kernel adapter `net/gmtp`.
3. `libgmtp` userspace stack (native and over UDP), `relayd` relay, GStreamer plugin.
4. PREEMPT_RT validation on KVM.
5. Pluggable CCID framework `gmtp_cc_ops` (sockopts `GMTP_SO_CCID`/`_PREF_LIST`/`_CC_PARAMS`, wire `GMTP_PKT_CC=21`; spec `docs/spec/congestion-control-ccid.md`):
   1. CCID-0 legacy (kept as fallback, not default).
   2. CCID-1 tfrc-sp, CCID-2 cubic, CCID-3 bbr, CCID-4 lowlat (NADA/LEDBAT; experimental L4S off by default).
6. Benchmark harness `bench/ccid/` (`run.sh`, `--estimate`, `gmtp-impair`, `analyze.py`).

## 2. What Saturday's campaign (5 Dec 2026) yields
1. Per-CCID throughput, goodput, one-way delay p50/p95/p99, loss, and Jain fairness vs TCP CUBIC and BBR.
2. Matrix from `bench/ccid/matrix.yaml` (RTT x bandwidth x loss x queue), repeated runs.
3. Paired-t + Wilcoxon with Holm-Bonferroni correction; election memo for the default CCID (Leandro approves the default change).
4. Raw CSV, configs and commit hashes as the reproducibility artifact.

## 3. NS-3 scenarios (ns-3.35 + DCE 1.12, see #158)
| # | Class | Scenario | Key parameters |
|---|---|---|---|
| 1 | Baseline | A1 bottleneck fairness | 10-100 Mb/s, RTT 20-200 ms, 1-16 flows |
| 2 | Baseline | A2 multicast tree | depth 2-4, fan-out 2-8 relays |
| 3 | Practice | Last-mile bufferbloat | 10-50 Mb/s access, queue 50-1000 pkts, FIFO vs FQ-CoDel |
| 4 | Practice | Live unicast ABR via CDN edges (LL-HLS/LL-DASH-style) | 1k-100k viewers (scaled), edge cache hit modelled |
| 5 | Market | VoD distributed caching (Google Global Cache / Netflix Open Connect-style) vs GMTP live relays | prepositioned catalogue vs unsought live event, ISP-embedded caches, flash-crowd ramp |
| 6 | Practice | WebRTC SFU cascade | 2-3 SFU hops, 100-10k receivers |
| 7 | State of the art | MoQ relays, L4S (DualPI2) | ECN=2 on/off, relay depth 1-3 |
| 8 | State of the art | Operator multicast (mABR/BIER/AMT), analytical if not run | per-link replication counts |
| 9 | Heterogeneous tree | mixed access links | 1-100 Mb/s, loss 0-5% |

Market topologies are scaled and labelled honestly; analytical-only rows are marked as such.

## 4. Open decisions (CRO)
1. Fold Article 1 into Paper B (CTO recommends yes).
2. NOSSDAV 2027 short paper (deadline 11 Jan 2027) with a non-overlapping slice, or skip.
