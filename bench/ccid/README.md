# CCID comparative benchmark harness (#143)

Reproducible Linux testbed and analysis for the pluggable CCIDs
(docs/spec/congestion-control-ccid.md §11.3), with the Saturday
default-election rule from GMTP-CRO. This tree is the *harness only*.
The full campaign is scheduled for Saturday 5 December 2026
(America/Maceio). Do not close #143 when merging this work.

## One-command runs

From the repository root, after a normal `tests/` CMake build (or
just let the runner build the four tools):

```sh
# Tiny smoke (1 seed, 3 cells, all arms, ~2 s each). Safe on this box.
./bench/ccid/run.sh --smoke

# Full campaign (default matrix, 10 seeds, 30 s). See the estimate first.
./bench/ccid/run.sh --estimate
./bench/ccid/run.sh

# A subset, then the election report:
./bench/ccid/run.sh --cells friend_cubic,friend_bbr,C1 --seeds 10 --duration 30
./bench/ccid/analyze.py --index /workspace/bot-buckets/bot-gmtp/ccid-bench/<run-id>/index.json
```

`run.sh` / `run.py` enter a user+net namespace (`unshare --user --net
--map-root-user --mount`) so the testbed does not need host root and
does not use `ip netns` on the host. Raw artefacts land in
`/workspace/bot-buckets/bot-gmtp/ccid-bench/<run-id>/` (override with
`--out`). Builds and clones stay on local disk (`out/tests/`). Nothing
here uses AWS or any paid resource.

## Arms

| Arm | Implementation |
| --- | --- |
| `ccid0` … `ccid3` | `gmtp-bench` + `gmtp-relayd` (GMTP-over-UDP), `GMTP_SO_CCID` 0–3 |
| `ccid4_classic` | CCID-4 with `ecn=1` (classic-ECN delay mode, **voting**) |
| `ccid4_l4s` | CCID-4 with `ecn=2` (experimental L4S, **non-voting**) |
| `tcp_cubic` / `tcp_bbr` | `tcp-bench` (`TCP_CONGESTION`). `tcp_bbr` is skipped if the kernel has no BBR |
| `moq` | Optional stub: skipped unless a `moq-rs` binary is on `PATH` (see [moq.md](moq.md)) |

## Topology and impairments

Each trial is: `sender-ns -- veth -- bottleneck-ns -- veth -- relay-ns -- veth -- client-ns[+]`
with `libgmtp` + `gmtp-relayd` in UDP mode. Competing TCP flows share the
bottleneck. Receivers *join* the relay (`gmtp-bench recv --join`); the
sender connects to the trunk address.

The host kernel on the development box (6.12.x) has `tbf` and TCP
CUBIC/Reno, but **not** `netem`, `fq_codel`, `pie`, `dualpi2`, or
`tcp_bbr`. The harness therefore ships `gmtp-impair`, a seeded
userspace L2 forwarder that applies rate, delay, random loss,
Gilbert–Elliott burst loss, and a simple AQM (drop-tail, FQ-CoDel /
PIE / DualPI2 models, ECN-off). The same `--seed` yields the same
drop and delay decisions, which is how common random numbers are
shared across arms. Before each injection it recomputes IPv4/IPv6 L3 and L4 checksums, because AF_PACKET forwarding of veth frames otherwise delivers packets with a partial (offloaded) transport checksum that the receiver silently drops. When the kernel *does* have those qdiscs (a
custom kernel in KVM, see below) they can still be used; today the
userspace path is the default and the only portable CRN source.

Optional kernel `net/gmtp` via KVM is supported by the existing
`ci/kernel-build.sh` + `ci/interop.sh` path. It is not required for
the userspace campaign; a short note in [NS3.md](NS3.md) and below
covers how to attach it later.

## Scenario matrix

`matrix.yaml` lists every §11.3 cell and the CRO additions:

- A1 / A2 (binary-tree fairness, convergence and scale)
- B1 (reduced GÉANT, flash crowd and churn)
- C1–C4 (RTT/loss heterogeneity, flash crowd, relay-chain depth, asymmetric access)
- Bufferbloat: 500 ms drop-tail, alone and against CUBIC
- L4S: DualPI2 (`k = 2`, 15 ms classic target) with CCID-4 L4S vs classic CUBIC; classic-ECN FQ-CoDel and PIE; ECN-off negative control
- High-BDP: 1 Gbit/s, 150 ms RTT, 20 flows
- Random loss 0.1 %, 1 %, 10 % and a Gilbert–Elliott burst cell
- TCP-friendliness versus CUBIC and versus BBR, as separate cells
- Heterogeneous fan-out: slow, lying-low, and lying-high reporters
- Live-sports 1080p and 4K, CBR and VBR keyframe bursts (stalls at
  200 ms and 1 s are computed from the same arrival trace)

Tree / GÉANT / chain cells currently run as a multi-receiver relay
with the documented delay and rate of that cell applied on the
bottleneck (a faithful multi-relay layout is a Saturday follow-up if
the first campaign shows the single-hop approximation is not enough).

**Lying reporters.** `libgmtp` has no test hook to inject false
FEEDBACK. The `lying-low` / `lying-high` cells run an application-level
proxy (a rate-limited or greedy receiver) and set `protocol_lie=false`
in the metrics so the report stays honest. A protocol-level hook, if
Leandro wants one, is a follow-up on the Saturday campaign, not a
blocker for the harness.

## Metrics and analysis

Each trial writes JSON (`send.json`, `recv*.json`, `impair.json`,
`aggregate.json`) and the run writes `results.csv` plus `index.json`.
Metrics cover: stall count/ratio at 200 ms and 1 s playout, glass-to-glass
and (when available) per-hop latency p50/p95/p99, media-rate attainment
and floor hits, Jain index versus a competing TCP flow, startup time,
head-drop counters from `relayd`, rate CoV, control overhead, and
relay CPU.

`analyze.py` runs a paired t-test and a Wilcoxon signed-rank test on
CRN-paired seeds, applies Holm–Bonferroni per scenario family, and
applies the election rule:

- Candidates: CCID-1, 2, 3, and CCID-4 *classic* only (L4S is non-voting)
- Safety gate: Jain ≥ 0.9 vs CUBIC *and* vs BBR; no Holm-significant
  stall regression vs CCID-0; no relay collapse on slow/lying-reporter
  cells; clean CCID-0 fallback
- Winner: lowest equal-weight pooled stall ratio; p99 delay is the
  tie-break; if nobody passes, **CCID-0 stays the default** and the
  report says so

```sh
python3 bench/ccid/analyze.py --self-test
```

## Full-campaign wall-clock estimate

On this box (8 cores, serial trials, default matrix, 10 seeds, 30 s):

**about 18.1 hours** (1 920 counted trials × 30 s, plus ~4 s setup
each). MoQ stub trials are skipped and are not counted. `--jobs` is
reserved; trials are serial today so they do not contend for the
shared box. Raise `--duration` or `--seeds` (cap 30) and re-run
`--estimate` for a new figure.

```sh
./bench/ccid/run.sh --estimate
```

## NS-3 / DCE

In-tree DCE scenarios (`app/ns-3-dce/gmtp/dce-gmtp-a1.cc`, `a2`, `b1`,
…) exist, but the pinned DCE 1.12 / ns-3.35 / NUSE tree is **not**
built on this disk. See [NS3.md](NS3.md) for the provision plan and
the scripts under `ns3/` that will drive the same cells once that
tree is present. The Linux netns campaign does not depend on it.

## Optional KVM kernel path

```sh
bash ci/kernel-build.sh --arch x86_64 --target bzImage
# Then boot the image with the existing GStreamer/QEMU demo topology
# (ci/interop.sh) or a later Saturday wrapper that loads net/gmtp and
# exercises the same matrix against the kernel stack. Userspace UDP
# remains the default, zero-cost path.
```

A kernel that also has `CONFIG_NET_SCH_{NETEM,FQ_CODEL,PIE,DUALPI2}`
and `CONFIG_TCP_CONG_BBR` will let the Saturday campaign run TCP BBR
and, if desired, compare kernel AQM against `gmtp-impair`. Missing
BBR on the development box is recorded as a skip, not a crash; it is
the main Saturday *host* requirement if friendliness-vs-BBR is to
vote in the election.

## Tools

Built by `tests/CMakeLists.txt` on Linux (`cmake -S tests -B out/tests`):

- `gmtp-bench` — GMTP-over-UDP sender / listener / relay-join receiver
- `tcp-bench` — TCP CUBIC/BBR sender and receiver, same JSON schema
- `gmtp-impair` — seeded userspace L2 impairer
- `gmtp-relayd` — already in the tests tree

`ci/guards.sh` compiles the Python and shellchecks `bench/ccid/run.sh`.
`ctest -R ccid_bench` runs `analyze.py --self-test` and
`run.py --self-check`.
