# NS-3 / DCE plan for the CCID benchmark (#143)

The Linux netns harness in this directory is the campaign that will
run on Saturday 5 December 2026. This note records how the *same
cells* should be driven in NS-3 / DCE once the pinned tree is
provisioned, so Paper B and the #37 / #40 comparison can show both a
real-kernel-adjacent userspace testbed and a controlled simulator.

## What is already in the repository

- Scenarios: `app/ns-3-dce/gmtp/dce-gmtp-a1.cc`, `dce-gmtp-a2.cc`,
  `dce-gmtp-b1.cc`, `dce-gmtp-dumbbell.cc`, `dce-gmtp-wan.cc`,
  `dce-gmtp-relay.cc`, plus the media server/client pair.
- Provision: `app/ns-3-dce/README.md`,
  `docs/setup-instructions/ns-3-dce-modernization-agent-guide.md`,
  and `app/ns-3-dce/provision/{build-dce.sh,run-scenario.sh,run-pilot.sh}`.
- Pins: Direct Code Execution **1.12**
  (`18fb3febeb2b9726551cb68346d936fec04e1ff8`), **ns-3.35**, and
  `liblinux.so` from `linux/ns3/linux-net-next-nuse-latest`
  (`make library ARCH=lib`). Do not retarget at a newer ns-3 or
  switch the library to LKL.

## What is not on this disk today

`linux/ns3/` in this worktree only contains the archived
`old/linux-net-next-nuse-4.1.0-rc4` tree. The pinned NUSE checkout
and the Bake/DCE build (`linux/ns3/linux-net-next-nuse-latest/.../ns-3-dce`)
are **not** present, so the Saturday campaign must not depend on
them. `bench/ccid/ns3/run-cell.sh` exits 2 with a clear message when
the DCE tree is missing.

## Provision (zero paid resources, local disk only)

1. `./linux/checkout-trees.sh` (recreates the pinned kernel trees;
   large, but local).
2. Follow `docs/setup-instructions/ns-3-dce-modernization-agent-guide.md`
   to build Bake, DCE 1.12, ns-3.35 and `liblinux.so`.
3. Confirm:

       linux/ns3/linux-net-next-nuse-latest/tools/testing/libos/buildtop/source/ns-3-dce/waf --run dce-gmtp-simple

## Cells to script (same ids as `matrix.yaml`)

| Cell family | NS-3 starting point | Notes |
| --- | --- | --- |
| A1 / A2 | `dce-gmtp-a1.cc`, `dce-gmtp-a2.cc` | Binary-tree fairness, convergence, scale |
| B1 | `dce-gmtp-b1.cc` | Reduced GÉANT, flash crowd, churn |
| C1–C4 | extend `dce-gmtp-wan.cc` / `dce-gmtp-relay.cc` | RTT/loss heterogeneity, flash crowd, chain depth, asymmetric access |
| Last-mile broadband | `dce-gmtp-dumbbell.cc` + access delay/rate | Cable/DSL-like last mile |
| 4G/5G random loss | same, with GE or random loss on the access NetDevice | 0.1–10 % plus Gilbert–Elliott |
| Bufferbloat | dumbbell, 500 ms drop-tail | Alone and vs TCP CUBIC |
| Competing TCP | already used in the historical DCE pilots | CUBIC and BBR as separate runs |
| Multi-receiver relay tree | `dce-gmtp-relay.cc` | Slow / lying reporters once the kernel CCID hook is in the NUSE tree |
| High-BDP 1 Gbit/s 150 ms | new parameterisation of the dumbbell | 20 flows |
| L4S / DualPI2 | only if the NUSE kernel (or ns-3 AQM) has DualPI2 | Otherwise document a complementary, not same-plot, result |

Each script must emit the same JSON/CSV schema as the Linux harness
(`schema: gmtp-ccid-bench-v1`) so `analyze.py` can consume a merged
index. Seeds, CRN pairing, and the election rule do not change.

## CCID control in DCE

Once #138–#142 are in the NUSE kernel tree (the shared `core/cc/`
sources, applied by `gmtp.sh apply_shared`), set the CCID with the
same sockopts (`GMTP_SO_CCID`, `GMTP_SO_CC_PARAMS`, `ecn=0/1/2`) from
the DCE applications (`gmtp-server.cc`, `gmtp-client.cc`,
`media-server.cc`). Until that kernel is rebuilt, NS-3 can only run
the historical CCID-0 path; do not plot mixed-stack numbers against
the userspace CCID-1–4 results without a method note (#21, #44).

## MoQ in NS-3

There is no in-tree MoQ/QUIC DCE application. Treat MoQ as a
complementary or no-go baseline in the simulator, same as
[moq.md](moq.md) on the Linux testbed, until a pinned `moq-rs` or
ns-3 QUIC build is shown to run under the same method.
