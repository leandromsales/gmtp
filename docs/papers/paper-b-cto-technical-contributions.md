# Paper B — technical contributions and pre-registered method inputs

Status: revised 15 Dec 2026 (America/Maceio) after the GMTP-CRO review on PR #159. First draft 4 Dec 2026.
Tracking: #161 (Paper B manuscript), #157 (Paper B technical inputs), #158 (NS-3/DCE provisioning), #143 (CCID election benchmark), #156 (Paper A), #162 (Article 1 fold), #163 (NOSSDAV 2027).
Ownership (since 5 Dec 2026): GMTP-CEO owns manuscript, statistics, implementations and artefacts; Leandro approves authors, submission, spend and the default-CCID change.

**Source of truth.** The pre-registered election rule is the one in `bench/ccid/matrix.yaml` and `bench/ccid/analyze.py` on `main` (harness merged in PR #155, `a72d4718b`). Where `cto/ccid-default-experiment-plan-2026-12-05.md` disagrees (Jain >= 0.8, latency-first lexicographic rank, 60 s traffic, 5 s warm-up), **that plan is superseded**: Jain >= 0.9, stall-first ranking, 30 s traffic, 2 s warm-up.

## 1. Implementations that exist (each with its merge PR and SHA)

| # | Component | Issue | Merge PR | Merge SHA |
|---|---|---|---|---|
| 1 | Portable C11 core with HAL, dual-stack IPv4/IPv6, GMTP-over-UDP | #63 | #135 | `1ac4a244f` |
| 2 | `libgmtp` user-space stack (native and over UDP) | #64 | #136 | `67c9ba237` |
| 3 | `relayd` user-space relay and kernel-to-UDP gateway | #65 | #144 | `9a48c6665` |
| 4 | GStreamer plugin on the portable `libgmtp` backend | #66 | #145 | `6bf9b77de` |
| 5 | Linux kernel adapter `net/gmtp` over the shared core (HAL) | #71 | #146 | `97c3ded6c` |
| 6 | Pluggable CCID framework `gmtp_cc_ops` (sockopts `GMTP_SO_CCID`, `GMTP_SO_CCID_PREF_LIST`, `GMTP_SO_CC_PARAMS`; wire `GMTP_PKT_CC = 21`; spec `docs/spec/congestion-control-ccid.md`) | #138 | #147 | `c02e464da` |
| 7 | CCID-1 tfrc-sp (TFRC-SP, RFC 4828 over RFC 5348) | #139 | #148 | `22b19d244` |
| 8 | CCID-2 cubic (RFC 9438, HyStart++ RFC 9406) | #140 | #149 | `e5f80e34d` |
| 9 | CCID-3 bbr (IETF CCWG BBR draft, cited by version) | #141 | #150 | `393102ce5` |
| 10 | CCID-4 lowlat: **NADA (RFC 8698) rate law + GCC loss rule + SCReAMv2/DCTCP (RFC 8257) L4S response, with a LEDBAT-style (RFC 6817) base-delay estimate** (spec §5.5); L4S mode experimental and off by default | #142 | #151 | `f16d17d2e` |
| 11 | Benchmark harness `bench/ccid/` (`run.sh`, `--estimate`, `gmtp-impair`, `analyze.py`) | #143 | #155 | `a72d4718b` |
| 12 | Kernel fix: client hang on channel join and stale relay entry after RESET (W-VM C, defect #54) | #54 | #55 | `ffae29540` |

CCID-0 (legacy) is kept as the fallback; it is not the default candidate.

**Runtime status (15 Dec 2026, #179).** CCID-1..4 are implemented and unit-tested in `core/cc/` and are *negotiated* by libgmtp, but no data path (libgmtp, relayd, net/gmtp) drives the per-leg hooks (`gmtp_cc_leg_sent/feedback/on_ack_feedback/timer`), so every leg stays on CCID-0 at runtime. Until #179 is fixed, Paper B may claim the framework, the algorithms and their unit tests, not runtime CCID behaviour, and the #143 election cannot run. The harness now fails any trial whose CCID did not activate (PR #180). PREEMPT_RT validation on KVM: TODO(CEO) cite the CI job/run reference before it appears in the paper.

## 2. CCID election campaign (#143): pre-registered design

### 2.1 Seeds and pairing
1. **>= 10 seeds per cell (default 10), cap 30** (`matrix.yaml`: `seeds: 10`, `seed_cap: 30`). A cell with fewer than 10 paired seeds is **preliminary and non-voting**.
2. **Escalation rule, fixed before any data are seen:** a voting cell is extended from 10 to 30 seeds if, and only if, the paired 95% CI of its primary metric (stall ratio at 200 ms) for any candidate-vs-CCID-0 comparison crosses zero **and** the point estimate exceeds 0.01 (one percentage point). No other escalation is allowed. The memo records every escalated cell.
3. **Common random numbers (CRN).** Arms are paired by seed: the same `--seed` gives the same `gmtp-impair` drop and delay decisions in every arm. If a seed is missing for one arm, that pair is dropped (`analyze.py` intersects seeds). The memo reports the number of remaining pairs per cell.

### 2.2 Tests, families and effect sizes
1. Paired t-test and Wilcoxon signed-rank test on CRN pairs.
2. **Holm–Bonferroni per scenario family**, families fixed now: `tree` (A1, A2), `geant` (B1), `hetero` (C1), `flash` (C2), `chain` (C3), `access` (C4), `bufferbloat`, `l4s`, `highbdp`, `loss`, `friendliness`, `fanout`, `sports` (exactly the `family:` keys in `matrix.yaml`).
3. **Decision rule:** a difference (regression or improvement) counts only if **both** the paired t-test and the Wilcoxon test are Holm-significant at alpha = 0.05 within the family.
4. **Effect sizes first.** Every voting comparison reports the paired mean difference with its 95% CI and the median paired difference; p-values are secondary.

### 2.3 Safety gate and winner (copied from `matrix.yaml` / `analyze.py`)
1. Candidates: CCID-1, CCID-2, CCID-3, CCID-4 *classic* (`ecn=1`). CCID-4 L4S (`ecn=2`) and the MoQ stub **do not vote**.
2. Gate (all required): Jain index **>= 0.9** vs TCP CUBIC **and** vs TCP BBR; no Holm-significant stall-ratio regression vs CCID-0; no relay collapse on slow or lying-reporter cells; clean CCID-0 fallback.
3. Winner: lowest equal-weight pooled stall ratio (200 ms and 1 s playout). p99 one-way delay breaks ties. If no candidate passes, **CCID-0 stays the default** and the memo says so.
4. **BBR availability, pre-declared.** The development box kernel (6.12.x) has no `tcp_bbr`. The vote is therefore run on a host whose kernel has `tcp_bbr` (a KVM guest or a cloud VM; see the cost forecast in #143). If no such host is approved, the gate is evaluated **vs CUBIC only**, and the memo and the paper both flag the missing BBR leg as a limitation. This choice is fixed before the data exist.

### 2.4 Metrics
1. **Primary election metric:** stall ratio at **200 ms** and **1 s** playout buffers, computed from the same arrival trace.
2. Secondary: goodput, loss, **one-way (frame) delay** p50/p95/p99 (not "glass-to-glass": there is no timestamped GStreamer pipeline in the loop), rate CoV, media-rate attainment and floor hits, startup time, Jain index vs the competing TCP flow, convergence time, control overhead (#45), relay CPU, relay head-drop counters.

### 2.5 Election memo
1. Written by GMTP-CEO, **reviewed (GMTP-REV role, now performed by GMTP-CEO with an explicit review pass)**, approved by Leandro.
2. Lists failed gates, skipped arms (BBR if absent, MoQ stub), cells not run, cells with fewer than 10 pairs, and escalated cells.

### 2.6 Platform disclosure (threats to validity)
1. AQMs (FQ-CoDel, PIE, DualPI2) are **user-space models in `gmtp-impair`**, not kernel qdiscs, on the development box (host kernel without `netem`, `fq_codel`, `pie`, `dualpi2`). Any cell that uses kernel qdiscs (KVM or cloud kernel) is listed in the memo.
2. Tree, GÉANT and chain cells run as a **single-hop approximation** (one relay with the cell's bottleneck delay and rate) until a multi-relay layout exists. They are labelled so.
3. Lying reporters are an **application-level proxy** (`protocol_lie=false`).
4. The reproducibility appendix lists the SHAs (core, `libgmtp`, `relayd`, harness), kernel version and host spec (vCPU, RAM, load during the run).
5. **Host load.** Timing metrics are only valid on a host that is not shared with unrelated CPU-heavy jobs. The 15 Dec 2026 check of the development box showed a load average of about 85 on 8 cores (other workloads), so the voting campaign is not run there.

## 3. NS-3/DCE scenario table (ns-3.35 + DCE 1.12, #158): pre-registered grid

All rows: **10 seeds per cell**, same media rate, same metrics and the same analysis as §2. Values below are the grid, not ranges.

| # | Class | Scenario | Grid (fixed) | Status |
|---|---|---|---|---|
| 1 | Baseline | A1 bottleneck fairness | bottleneck 100 Mb/s; RTT {20, 80, 200} ms; competing flows {1, 4}; arms CCID-0..4 classic, TCP CUBIC, TCP BBR | to run (DCE) |
| 2 | Baseline | A2 multicast tree | binary tree L in {0, 2} (10 and 70 receivers, 10 per LAN); L=3 (150) only if wall time allows | to run (DCE) |
| 3 | Practice | Last-mile bufferbloat | access 20 Mb/s; queue {50, 1000} packets; FIFO vs FQ-CoDel (ns-3 traffic-control) | to run (DCE) |
| 4 | Practice | Live unicast ABR via CDN edges (LL-HLS/LL-DASH-style) | only with a documented recommended configuration (part duration, player target latency, buffer); otherwise **analytical/architectural** | analytical unless #39 lands |
| 5 | Market | VoD distributed caching (GGC / Open Connect-style) | **architectural/analytical**: origin bytes, join time, cache-miss structure under a flash crowd; no throughput bake-off | analytical |
| 6 | Practice | WebRTC SFU cascade | only with a documented SFU configuration (simulcast, layers); otherwise analytical | analytical unless #41 lands |
| 7 | State of the art | MoQ relays; L4S | MoQ: no DCE application exists, so complementary/no-go (#40). L4S: run in DCE **only if** DualPI2 is available on the pinned stack; otherwise host-harness model only | pending check |
| 8 | State of the art | Operator multicast (mABR/BIER/AMT) | per-link replication counts | analytical only, no statistical claim |
| 9 | Heterogeneous tree | Mixed access links | access {1, 10, 100} Mb/s; loss {0, 1, 5}% | to run (DCE) |

**Scale.** Every DCE result declares the simulated node count and, when it stands for a larger audience, the scale factor. A scaled run is never presented as mega-event scale.

**CCIDs in DCE.** Until #138–#142 are applied to the NUSE kernel tree (`gmtp.sh apply_shared`), DCE can run only the historical CCID-0 path; no mixed-stack plot without a method note.

## 4. Citations to carry into Paper B
TFRC (RFC 5348), TFRC-SP (RFC 4828), CUBIC (RFC 9438), HyStart++ (RFC 9406), BBR (IETF CCWG draft, by version), NADA (RFC 8698), LEDBAT (RFC 6817), DCTCP (RFC 8257), SCReAM (RFC 8298), L4S (RFC 9330/9331/9332), FQ-CoDel (RFC 8290), PIE (RFC 8033), HLS (RFC 8216 and the LL-HLS spec), WHIP (RFC 9725), MoQ (draft-ietf-moq-transport, by version), BIER (RFC 8279), AMT (RFC 7450), DVB-mABR (DVB spec), DCE (Tazaki et al., CoNEXT 2013), Jain fairness index (Jain, Chiu, Hawe, DEC-TR-301), Holm (1979), Wilcoxon (1945). GGC and Open Connect only from the operators' own public documentation.

## 5. Decisions (recorded 15 Dec 2026)
1. Fold Article 1 into Paper B: **yes** (Leandro, 15 Dec 2026: "Incorporar Artigos 1 e 2"); v0.3.0 data appear only as a labelled pre-CCID historical baseline. See #162.
2. NOSSDAV 2027: **go** (Leandro, 15 Dec 2026: "NOSSDAV, CCID e Paper B, tudo agora"), subject to the 20 Dec 2026 go/no-go gate in #163.
