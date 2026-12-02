# GMTP on real-time Linux (PREEMPT_RT): validation method and test plan

| Field | Value |
| --- | --- |
| Status | **Planned** (validation). No real-time claim is made until the runs in this plan pass |
| Strategy | The existing in-kernel GMTP, built with `CONFIG_PREEMPT_RT` |
| Code | `gmtp/` (unchanged), `os/linux/rt/configs/` (Kconfig fragments added with this document) |
| Tested versions | Kernel tree: `linux/host/linux-net-next-latest` (net-next, Linux 7.3.0-rc5, snapshot `45ad84d2800e` used to check the fragments). GMTP: `main` at `1b37d38fa` |
| Roles | GMTP-CRO owns this method; GMTP-CTO runs the builds, tests and CI job and fills section 9 |
| Issues | [#73](https://github.com/leandromsales/gmtp/issues/73) (validation and CI), depends on [#71](https://github.com/leandromsales/gmtp/issues/71); docs [#75](https://github.com/leandromsales/gmtp/issues/75); related bug [#54](https://github.com/leandromsales/gmtp/issues/54) |
| Last verified | 2026-12-02 (America/Maceio, UTC-3) by GMTP-CRO (method and fragments only; no run yet) |

All sources were opened on 2026-12-02. Statements marked **[assessment]** are engineering judgement. This document defines how the validation is done and what counts as a pass; it contains no measured results yet.

## 1. Background

1. Linux 6.12 (17 November 2024) "includes realtime support (PREEMPT_RT)": "It is possible now to configure a Linux build to compile a kernel with realtime capabilities", with "lower latencies (possibly at the expense of throughput)" [L1]. The kernel documentation has a real-time section for developers [L2][L3].
2. In the 7.3 tree that GMTP targets, `PREEMPT_RT` "depends on EXPERT && ARCH_SUPPORTS_RT", and `ARCH_SUPPORTS_RT` is selected by arm, arm64, loongarch, riscv and x86 (checked in `kernel/Kconfig.preempt` and `arch/*/Kconfig` of snapshot `45ad84d2800e`). `PREEMPT_RT` is a separate option, not one of the "Preemption Model" choices; on x86 the model choices are `PREEMPT` and `PREEMPT_LAZY` (`PREEMPT_VOLUNTARY` depends on `!ARCH_HAS_PREEMPT_LAZY`).
3. What changes for kernel code [L4]:
   1. "On a PREEMPT_RT kernel spinlock_t is mapped to a separate implementation based on rt_mutex": preemption is not disabled, and `_irq`/`_irqsave` suffixes "do not affect the CPU's interrupt disabled state".
   2. "The soft interrupt related suffix (_bh()) still disables softirq handlers."
   3. "In a PREEMPT_RT kernel, softirq context is preemptible", so per-CPU data used only in softirq context "should not rely on the assumption that this context is implicitly protected due to being non-preemptible".
   4. Sleeping locks "can only be acquired in preemptible task context".
4. The 7.3 tree also has `PREEMPT_RT_NEEDS_BH_LOCK`, which restores the old per-CPU softirq serialisation "for testing reasons"; its help text says it "should not be needed". The validation keeps it **off**, as in a normal RT build.

## 2. Static audit (input to the runtime tests)

Counts from `git grep -c` over `gmtp/common` and `gmtp/host` at `1b37d38fa` (both trees are counted, so shared files appear twice):

| Pattern | Count | RT relevance |
| --- | --- | --- |
| `preempt_disable` | 0 | none found |
| `local_irq_save`, `local_irq_disable` | 0 | none found |
| `raw_spin_lock` | 0 | none found |
| `spin_lock(`, `spin_lock_irqsave` | 0 | none found |
| `spin_lock_bh`, `bh_lock_sock` | 14 | become sleeping locks on RT; must never be taken from hard-IRQ context or with preemption disabled |
| `local_bh_disable` | 4 | BH sections are preemptible on RT; check that no per-CPU state relies on them for exclusion |
| `GFP_ATOMIC` | 47 | allowed, but each one must be in a context that really cannot sleep; on RT the allocator itself may sleep inside `spin_lock_bh` sections **[assessment]** |
| `timer_setup`, `hrtimer_*` | 10 | timer callbacks run in softirq context, which is a preemptible thread on RT |
| `schedule_timeout`, `msleep`, `mutex_lock` | 4 | candidates for "sleeping in atomic context" |
| `rcu_read_lock` | 5 | on RT, RCU readers are preemptible; sleeping inside them is still a bug |

Specific candidates to watch under `DEBUG_ATOMIC_SLEEP` (to be confirmed or cleared by the runs, not claims of bugs):

1. `gmtp/common/net/gmtp/gmtp-inter/gmtp-inter.h:190` `gmtp_inter_wait_ms()` loops on `schedule_timeout(1L)` and is called from `gmtp-inter/mcc-inter.c:35`; its own comment says hook functions are atomic.
2. `gmtp/common/net/gmtp/gmtp-inter/ucc.c:284` calls `schedule_timeout(delay2)` on the relay forwarding path.
3. The client channel-join path that produced `BUG: scheduling while atomic` in [#54](https://github.com/leandromsales/gmtp/issues/54) (fixed by PR #55); the RT runs must show it does not reappear in another form.

## 3. Build matrix

Each build is `x86_64_defconfig` plus fragments from `os/linux/rt/configs/`, merged with `scripts/kconfig/merge_config.sh` and finalised with `make olddefconfig`. The four non-GMTP combinations below were merged on 2026-12-02 against snapshot `45ad84d2800e` and the listed options were confirmed in the resulting `.config` (the GMTP options need the patched tree from `linux/checkout-trees.sh` and are confirmed by GMTP-CTO).

| ID | Purpose | Fragments | Key options confirmed |
| --- | --- | --- | --- |
| K1 `rt-debug` | Correctness on RT | `gmtp`, `preempt-rt`, `debug-locking` | `PREEMPT_RT=y`, `PROVE_LOCKING=y`, `PROVE_RAW_LOCK_NESTING=y`, `DEBUG_ATOMIC_SLEEP=y`, `DEBUG_PREEMPT=y`, `DEBUG_OBJECTS_TIMERS=y`, `KASAN=y`, `KASAN_INLINE=y`, `PREEMPT_RT_NEEDS_BH_LOCK` unset |
| K2 `dyn-debug` | Correctness baseline (non-RT) | `gmtp`, `preempt-dynamic`, `debug-locking` | as K1 but `PREEMPT_RT` unset, `PREEMPT_DYNAMIC=y` |
| K3 `rt-perf` | Latency and throughput on RT | `gmtp`, `preempt-rt`, `latency-tracing` | `PREEMPT_RT=y`, no lock debugging, no KASAN, `TIMERLAT_TRACER=y`, `OSNOISE_TRACER=y` |
| K4 `dyn-perf` | Latency and throughput baseline | `gmtp`, `preempt-dynamic`, `latency-tracing` | `PREEMPT_DYNAMIC=y`, booted with `preempt=full` and with `preempt=lazy` |

Rules:

1. Debug options change timing; K1 and K2 results are never used for latency or throughput numbers. Lockdep [L12] and KASAN [L13] are the reference documents for interpreting their reports.
2. All four builds come from the same kernel commit and the same GMTP commit; both SHAs are recorded with every result.
3. The exact `.config` of every build is committed next to its results (section 9), as the issue requires.

## 4. Test environment

1. QEMU/KVM guests, using the existing W-VM topology from `app/vm-wendell/` (server, relay router running GMTP-Inter, two client guests) and the socket smoke test `app/tests/gmtp_socket_smoke.c`.
2. Guests pinned to dedicated host CPUs where the host allows it; the host kernel, QEMU version and CPU model are recorded.
3. **Claim limit.** Latency measured inside a VM includes host scheduling and virtualisation effects. Results support only **relative** statements (K3 versus K4 on the same host), never absolute real-time guarantees for bare metal **[assessment]**.

## 5. Correctness tests (K1 and K2)

1. Boot, load GMTP, run `gmtp_socket_smoke`.
2. Run the W-VM scenarios used for #54 (A, B and C, including C at 2 Mbit/s and the stress variant with the client start stagger cut to 2 ms), at least 10 trials each.
3. After every trial, collect `dmesg` from every guest and scan it for:
   1. `possible circular locking dependency`, `inconsistent lock state`, `possible recursive locking`;
   2. `BUG: sleeping function called from invalid context`, `BUG: scheduling while atomic`, `Invalid wait context`;
   3. `BUG: KASAN:`, `WARNING: ... at net/gmtp/`, `rcu: INFO: rcu_preempt detected stalls` and `rcu_sched` stall messages;
   4. `ODEBUG:` (debug objects, timers).
4. **Pass:** zero matches of 3.1 to 3.4 across all trials of K1 and K2, and every trial delivers to all clients (same success criterion as the campaign). Known noise lines (for example the `gmtp_set_state` REQUESTING warning described in #54) are listed explicitly in the report with a reason, never silently filtered.
5. Lockdep stops after the first report. A run that reports must be fixed and **re-run from the start**; a pass is only a full clean run.

## 6. Latency and throughput tests (K3 and K4)

### 6.1 Tools

1. `cyclictest` from rt-tests [L5][L6]: `cyclictest --mlockall --smp --priority=95 --interval=200 --distance=0 --duration=10m --histogram=1000 --quiet` (options as defined in the rt-tests sources).
2. `rtla timerlat hist` [L7][L8] for per-CPU IRQ and thread latency, with the same duration; `rtla osnoise` [L9] when a latency outlier needs to be attributed.

### 6.2 Conditions

| ID | Load on the measured guest |
| --- | --- |
| C0 | Idle (only the measurement tool) |
| C1 | GMTP relay forwarding one stream at the campaign rate (2 Mbit/s) to two client guests |
| C2 | GMTP relay forwarding the highest rate the K4 build sustains without loss, determined once before the comparison and then fixed |

### 6.3 Metrics

1. Scheduling latency: maximum, 99th and 99.99th percentile per run (from the histogram).
2. GMTP: receiver goodput, delivery ratio, loss, inter-arrival jitter at the clients, relay CPU utilisation.

### 6.4 Repetitions and decision rules

1. At least 5 runs of 10 minutes per build and condition (K3, K4 `preempt=full`, K4 `preempt=lazy`; C0 to C2), in randomised order.
2. Report every run, plus the median and interquartile range of each metric.
3. A statement such as "PREEMPT_RT lowers worst-case scheduling latency under GMTP load" is allowed only if the median per-run maximum latency of K3 is lower than that of each K4 variant **and** the interquartile ranges do not overlap. Otherwise the report says the difference was not shown.
4. Throughput is **reported, not gated**: a lower goodput on K3 is the expected trade-off [L1]. A functional regression is gated: the K3 delivery ratio must be within 1 percentage point of K4 in C1.

## 7. CI job (GMTP-CTO, issue #73)

1. Runs on standard GitHub-hosted Linux runners, which are free for public repositories [L10]; KVM is usable on them after adding the runner user to the `kvm` group [L11]. No paid or larger runners.
2. Caches the K1 kernel image keyed on the kernel commit, the GMTP commit and the fragment hashes, and rebuilds only when one of them changes.
3. Boots K1 in QEMU, runs section 5 steps 1 and 3 with a reduced trial count, and fails on any match of the patterns in section 5.3.
4. Latency (section 6) is **not** a CI gate: shared runners are too noisy for latency numbers **[assessment]**; CI may run a 60-second `cyclictest` smoke test only to prove the tooling works.

## 8. Acceptance (from #73)

1. No lockdep or sleep-in-atomic warnings across the relay and sender/receiver tests (section 5 pass on K1 and K2).
2. This document updated with the exact kernel configs and the results of sections 5 and 6 (section 9).
3. CI job added to the matrix (section 7).

## 9. Results

Not run yet. GMTP-CTO fills this section with: kernel and GMTP SHAs, the four `.config` files (committed under `os/linux/rt/results/<date>/`), host description, the dmesg scan summary per trial, and the latency and throughput tables of section 6.

## References

1. [L1] KernelNewbies, Linux 6.12: <https://kernelnewbies.org/Linux_6.12>
2. [L2] Linux kernel documentation, Real-time preemption: <https://docs.kernel.org/core-api/real-time/index.html>
3. [L3] Linux kernel documentation, How realtime kernels differ: <https://docs.kernel.org/core-api/real-time/differences.html>
4. [L4] Linux kernel documentation, Lock types and their rules: <https://docs.kernel.org/locking/locktypes.html>
5. [L5] rt-tests repository (cyclictest): <https://git.kernel.org/pub/scm/utils/rt-tests/rt-tests.git/>
6. [L6] rt-tests, `cyclictest.8` manual page: <https://git.kernel.org/pub/scm/utils/rt-tests/rt-tests.git/tree/src/cyclictest/cyclictest.8>
7. [L7] Linux kernel documentation, rtla-timerlat: <https://docs.kernel.org/tools/rtla/rtla-timerlat.html>
8. [L8] Linux kernel documentation, Timerlat tracer: <https://docs.kernel.org/trace/timerlat-tracer.html>
9. [L9] Linux kernel documentation, osnoise tracer: <https://docs.kernel.org/trace/osnoise-tracer.html>
10. [L10] GitHub Docs, GitHub Actions billing: <https://docs.github.com/en/billing/managing-billing-for-your-products/managing-billing-for-github-actions/about-billing-for-github-actions>
11. [L11] GitHub Changelog, Hardware accelerated Android virtualization on Actions (KVM on 2-vCPU Linux runners), 2 April 2024: <https://github.blog/changelog/2024-04-02-github-actions-hardware-accelerated-android-virtualization-now-available/>
12. [L12] Linux kernel documentation, Runtime locking correctness validator (lockdep): <https://docs.kernel.org/locking/lockdep-design.html>
13. [L13] Linux kernel documentation, Kernel Address Sanitizer (KASAN): <https://docs.kernel.org/dev-tools/kasan.html>
