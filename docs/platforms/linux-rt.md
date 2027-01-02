# GMTP on real-time Linux (PREEMPT_RT): validation method and test plan

| Field | Value |
| --- | --- |
| Status | **In progress** (first partial run, section 9). No real-time claim is made until the runs in this plan pass |
| Strategy | The existing in-kernel GMTP, built with `CONFIG_PREEMPT_RT` |
| Code | `gmtp/` (unchanged), `os/linux/rt/configs/` (Kconfig fragments), `os/linux/rt/scripts/merge-configs.sh` (builds K1 to K4 and checks the merge), `os/linux/rt/audit/count-live.py` (static audit counts) |
| Tested versions | Kernel tree: `linux/host/linux-net-next-latest` (net-next, Linux 7.3.0-rc5, snapshot `45ad84d2800e` used to check the fragments). GMTP: `main` at `1b37d38fa`. Tools to be pinned and recorded with every result: rt-tests tag `v2.11` (tag object `711978b9a377f97d4b04e8e1a4a91ef412942ebc`, commit `62da2befac98f811af8e56f2b7992fb09faa33d6`), `rtla` built from the same kernel tree as the kernel under test (section 6.1) |
| Roles | GMTP-CRO owns this method; GMTP-CTO runs the builds, tests and CI job and fills section 9 |
| Issues | [#73](https://github.com/leandromsales/gmtp/issues/73) (validation and CI), depends on [#71](https://github.com/leandromsales/gmtp/issues/71); docs [#75](https://github.com/leandromsales/gmtp/issues/75); related bug [#54](https://github.com/leandromsales/gmtp/issues/54) |
| Last verified | 2026-12-02 (America/Maceio, UTC-3) by GMTP-CRO (method and fragments only; no run yet) |

All sources were opened on 2026-12-02. Statements marked **[assessment]** are engineering judgement. This document defines how the validation is done and what counts as a pass; it contains no measured results yet.

## 1. Background

1. Linux 6.12 (17 November 2024) "includes realtime support (PREEMPT_RT)": "It is possible now to configure a Linux build to compile a kernel with realtime capabilities", with "lower latencies (possibly at the expense of throughput)" [L1]. The kernel documentation has a real-time section for developers [L2][L3].
2. In the 7.3 tree that GMTP targets, `PREEMPT_RT` "depends on EXPERT && ARCH_SUPPORTS_RT && !COMPILE_TEST" (`kernel/Kconfig.preempt:94`), and `ARCH_SUPPORTS_RT` is selected by arm, arm64, loongarch, riscv and x86 (checked in `kernel/Kconfig.preempt` and `arch/*/Kconfig` of snapshot `45ad84d2800e`). `PREEMPT_RT` is a separate option, not one of the "Preemption Model" choices; on x86 the model choices are `PREEMPT` and `PREEMPT_LAZY` (`PREEMPT_VOLUNTARY` depends on `!ARCH_HAS_PREEMPT_LAZY`).
3. What changes for kernel code [L4]:
   1. "On a PREEMPT_RT kernel spinlock_t is mapped to a separate implementation based on rt_mutex": preemption is not disabled, and `_irq`/`_irqsave` suffixes "do not affect the CPU's interrupt disabled state".
   2. "The soft interrupt related suffix (_bh()) still disables softirq handlers."
   3. "In a PREEMPT_RT kernel, softirq context is preemptible", so per-CPU data used only in softirq context "should not rely on the assumption that this context is implicitly protected due to being non-preemptible".
   4. Sleeping locks "can only be acquired in preemptible task context".
4. The 7.3 tree also has `PREEMPT_RT_NEEDS_BH_LOCK`, which restores the old per-CPU softirq serialisation "for testing reasons"; its help text says it "should not be needed". The validation keeps it **off**, as in a normal RT build.

## 2. Static audit (input to the runtime tests)

**Scope.** `gmtp/common` plus the three host-only regular files `gmtp/host/net/gmtp/{gmtp.h,ipv4.c,proto.c}` at `1b37d38fa`. Every other entry under `gmtp/host` is a symlink (git mode 120000) into `gmtp/common`; `git grep` reads the link text, not the target, so a symlink is never a second copy and nothing is counted twice. Shared files are counted once.

**Method.** Plain `git grep` also matches commented-out code, so the numbers below come from a script that reads each regular `.c`/`.h` file with `git show`, skips symlinks, blanks `/* */` and `//` comments and counts the lines that still match:

```sh
python3 os/linux/rt/audit/count-live.py --rev 1b37d38fa            # the counts below
python3 os/linux/rt/audit/count-live.py --rev 1b37d38fa --list     # file:line of every hit
git grep -n -F 'spin_lock_bh' 1b37d38fa -- gmtp/common gmtp/host   # raw hits, comments included
```

The script reads 38 regular files (35 in `gmtp/common`, 3 in `gmtp/host`) and skips 39 symlinks. Differences from raw `git grep` counts are commented-out code: `spin_lock_bh` at `minisocks.c:122-123` (a "FIXME" note), `bh_lock_sock(nsk)` at `ipv4.c:508` (inside a commented block), four `setup_timer` lines and the `schedule_timeout` mention in the comment of `gmtp-inter.h:188`.

| Pattern | Live count | RT relevance |
| --- | --- | --- |
| `preempt_disable` | 0 | none found |
| `local_irq_save`, `local_irq_disable` | 0 | none found |
| `raw_spin_lock` | 0 | none found |
| `spin_lock(`, `spin_lock_irqsave` | 0 | none found |
| `spin_lock_bh` | 4 (`gmtp-inter.c:69`, `hash/hash_client.c:62,105,145`) | become sleeping locks on RT; must never be taken from hard-IRQ context or with preemption disabled |
| `bh_lock_sock` | 7 (`timer.c:105,228,289,334`, host `ipv4.c:261,438`, host `proto.c:737`) | same; `spin_lock_bh` + `bh_lock_sock` = 11, which is the figure in #73 |
| `lock_sock` (substring, includes the 7 `bh_lock_sock`) | 25 | process-context socket lock; may sleep, which is fine in process context |
| `local_bh_disable` | 4 | BH sections are preemptible on RT; per-CPU data would have to be checked, and there is none (next row) |
| per-CPU data (`DEFINE_PER_CPU`, `this_cpu_*`, `per_cpu(`) | 0 | no per-CPU state relies on BH sections for exclusion; the only `per_cpu(softnet_data, i)` (`gmtp-inter.c:148`) is inside a commented-out block |
| `GFP_ATOMIC` | 47 (42 in `gmtp/common`, 5 in the host-only files) | the RT allocator uses sleeping locks internally, which is "generally not a problem" because RT moves most such contexts into threads; what stays problematic is allocating or freeing while preemption or interrupts are **explicitly** disabled [L3]. GMTP has 0 such sections (rows above), so a `GFP_ATOMIC` call inside a `spin_lock_bh` section is acceptable on RT, and one in a sleepable context is only conservative **[assessment]**. The first pass in #73 reported 40; I could not reproduce that number with any scope (42 + 5 = 47), so this figure supersedes it |
| `timer_setup` | 6 (`gmtp-inter.c:457`, `hash-inter.c:116,171,176`, `ucc.c:281`, `timer.c:349`) | timer callbacks run in softirq context, a preemptible thread on RT; matches #73 |
| `hrtimer_*` | 0 | none found |
| `mod_timer` / `sk_reset_timer` | 7 / 7 | arming sites for the timers above |
| `schedule_timeout` | 3 (`gmtp-inter.h:195`, `gmtp-inter/ucc.c:284`, `output.c:735`) | candidates for "sleeping in atomic context", see below |
| `msleep`, `mutex_lock` | 0 | none found |
| `rcu_read_lock` | 5 | on RT, RCU readers are preemptible; sleeping inside them is still a bug |
| `nf_register_net_hook` | 5 (`gmtp-inter.c:397,403,409,415`, host `ipv4.c:1468`) | the relay path runs inside these hooks, and `nf_hook()` holds `rcu_read_lock()` (`include/linux/netfilter.h:249` in the 7.3 snapshot) |
| `schedule_work` | 1 (`input.c:262`) | the #55 channel-join deferral, with `kmalloc(GFP_ATOMIC)` at `input.c:253` |

Reconciliation with the first pass in #73: 0 / 0 / 0 for the first three rows, 11 for `spin_lock_bh` plus `bh_lock_sock`, and 6 timer set-ups reproduce exactly. `GFP_ATOMIC` is 47, not 40 (above).

Specific candidates to watch under `DEBUG_ATOMIC_SLEEP` (to be confirmed or cleared by the runs, not claims of bugs):

1. `gmtp/common/net/gmtp/gmtp-inter/gmtp-inter.h:190` `gmtp_inter_wait_ms()` loops on `schedule_timeout(1L)` without ever setting a task state, so the call enters the scheduler without sleeping (`kernel/time/sleep_timeout.c`, "`TASK_RUNNING` - the scheduler is called, but the task does not sleep at all"). It is called from `gmtp-inter/mcc-inter.c:35` on the hook path; its own comment says hook functions are atomic.
2. `gmtp/common/net/gmtp/gmtp-inter/ucc.c:284` calls `schedule_timeout(delay2)` right after arming `delay_cc_timer`. `gmtp_inter_delay_cc()` is reached from the hook path (`output-inter.c:184` through `ucc.congestion_control`) **and** from the timer callback `gmtp_inter_xmit_timer()` (`ucc.c:220`), which runs in timer softirq.
3. The client channel-join path that produced `BUG: scheduling while atomic` in [#54](https://github.com/leandromsales/gmtp/issues/54) (fixed by PR #55); the RT runs must show it does not reappear in another form.

Expected-safe, listed so that it is not flagged: `output.c:735` `gmtp_wait_for_delay()` ("to delay the send time in process context") calls `prepare_to_wait` and `release_sock` before `schedule_timeout`.

## 3. Build matrix

Each build is `x86_64_defconfig` plus fragments from `os/linux/rt/configs/`, merged with `scripts/kconfig/merge_config.sh` and finalised with `make olddefconfig`. `os/linux/rt/scripts/merge-configs.sh KERNEL_TREE OUT_DIR` does this for all four builds, fails if any option requested by a fragment is missing from the final `.config`, and writes the two `diffconfig` reports required below. The four combinations were merged on 2026-12-02 against snapshot `45ad84d2800e`, with the `net/Kconfig` hunk of `linux/patches/host-linux-net-next-latest/registration.diff` and the GMTP Kconfig files in place, and the options listed were confirmed in the resulting `.config`.

| ID | Purpose | Fragments | Key options confirmed |
| --- | --- | --- | --- |
| K1 `rt-debug` | Correctness on RT | `gmtp`, `preempt-rt`, `debug-locking` | `PREEMPT_RT=y`, `PREEMPT_LAZY=y` (choice default), `PREEMPT_DYNAMIC=y`, `RCU_BOOST=y`, `EXPERT=y`, `HZ=1000`, `PROVE_LOCKING=y`, `PROVE_RAW_LOCK_NESTING=y`, `PROVE_RCU=y`, `DEBUG_ATOMIC_SLEEP=y`, `DEBUG_PREEMPT=y`, `DEBUG_OBJECTS_TIMERS=y`, `DEBUG_OBJECTS_WORK=y`, `SOFTLOCKUP_DETECTOR=y`, `DETECT_HUNG_TASK=y`, `WQ_WATCHDOG=y`, `KASAN=y`, `KASAN_INLINE=y`, `PREEMPT_RT_NEEDS_BH_LOCK` unset |
| K2 `dyn-debug` | Correctness baseline (non-RT) | `gmtp`, `preempt-dynamic`, `debug-locking` | as K1, but `PREEMPT_RT` unset and `RCU_BOOST` unset; `PREEMPT_LAZY=y`, `PREEMPT_DYNAMIC=y`, `EXPERT=y` as in K1 |
| K3 `rt-perf` | Latency and throughput on RT | `gmtp`, `preempt-rt`, `latency-tracing` | `PREEMPT_RT=y`, `PREEMPT_LAZY=y`, `PREEMPT_DYNAMIC=y`, `RCU_BOOST=y`, `EXPERT=y`, `HZ=1000`, no lock debugging, no KASAN, `TIMERLAT_TRACER=y`, `OSNOISE_TRACER=y` |
| K4 `dyn-perf` | Latency and throughput baseline | `gmtp`, `preempt-dynamic`, `latency-tracing` | as K3 but `PREEMPT_RT` unset and `RCU_BOOST` unset |

`GMTP` is a `tristate`; every build sets `CONFIG_GMTP=y` (built in), as `linux/build-host-kernel.sh` does today. `GMTP_INTER` depends on `NETFILTER` in `gmtp/common/net/gmtp/gmtp-inter/Kconfig` (issue #71); the code calls `nf_register_net_hook`. `gmtp.fragment` also forces `CONFIG_NETFILTER=y`.

### 3.1 Preemption mode is part of the treatment

In the 7.3 tree the "Preemption Model" choice defaults to `PREEMPT_LAZY if ARCH_HAS_PREEMPT_LAZY` (`kernel/Kconfig.preempt`) and `PREEMPT_DYNAMIC` is on by default on x86, so an RT kernel booted without parameters runs in **lazy** mode, and `preempt=full` and `preempt=lazy` are accepted on RT builds as well (`sched_dynamic_mode()` in `kernel/sched/core.c`). Therefore:

1. Every run boots with an explicit `preempt=full` or `preempt=lazy`. K3 is run in both modes, and **each K3 mode is compared only with the K4 run of the same mode** (K3 `full` against K4 `full`, K3 `lazy` against K4 `lazy`). K1 is run in both modes and K2 in both modes for the correctness runs.
2. Every run records the `Dynamic Preempt:` line of the boot log and the content of `/sys/kernel/debug/sched/preempt`, and the value of `CONFIG_HZ` (1000 in all four builds; relevant because `gmtp-inter/mcc-inter.c:29-35` computes `final_delay` in jiffies but passes it to `gmtp_inter_wait_ms()`, which treats it as milliseconds; the two are equal only at `HZ=1000`, a note for #71).

### 3.2 Configuration differences other than the preemption model

`PREEMPT_RT` changes more than the preemption model through Kconfig dependencies. `diffconfig` between the merged configurations (2026-12-02) shows, for K4 to K3 and for K2 to K1 alike:

1. Turned on or changed by RT: `PREEMPT_RT`, `RCU_BOOST=y` with `RCU_BOOST_DELAY=500`, `COMPACT_UNEVICTABLE_DEFAULT` 1 to 0.
2. Turned off on RT builds: `SOFTIRQ_ON_OWN_STACK`, `TRANSPARENT_HUGEPAGE`, `SCHED_PROXY_EXEC` (each has `!PREEMPT_RT` in its Kconfig definition) and `NET_RX_BUSY_POLL` (`default y if !PREEMPT_RT || (PREEMPT_RT && !NETCONSOLE)`; `x86_64_defconfig` sets `NETCONSOLE=y`), which matters for network throughput; also `QUEUED_RWLOCKS`, `NUMA_BALANCING`, `IO_URING_ZCRX`, `DRM_I915` and its helpers and a few more, which follow from the `diffconfig` output and were not analysed one by one. K2 to K1 additionally loses `DEBUG_MUTEXES`, `DEBUG_RWSEMS` and `DETECT_HUNG_TASK_BLOCKER`.
3. `EXPERT=y` is set in both `preempt-rt.fragment` and `preempt-dynamic.fragment`, so it is no longer a difference.

These changes are part of the "PREEMPT_RT" treatment: a latency or throughput difference between K3 and K4 is a difference between the two configurations as a whole, not only the preemption model **[assessment]**. Section 9 requires the two `diffconfig` reports to be committed with the results.

Rules:

1. Debug options change timing; K1 and K2 results are never used for latency or throughput numbers. Lockdep [L12] and KASAN [L13] are the reference documents for interpreting their reports.
2. All four builds come from the same kernel commit and the same GMTP commit; both SHAs are recorded with every result.
3. The exact `.config` of every build and the two `diffconfig` reports are committed next to its results (section 9), as the issue requires.

## 4. Test environment

1. QEMU/KVM guests, using the existing W-VM topology from `app/vm-wendell/` (server, relay router running GMTP-Inter, two client guests) and the socket smoke test `app/tests/gmtp_socket_smoke.c`. `run-wvm.sh` boots the guests with `quiet panic=5`; the validation runs must override this (section 5.2).
2. **Host controls for section 6 (mandatory).**
   1. Every guest vCPU is pinned to its own dedicated host CPU. The QEMU emulator thread and I/O threads of each guest (and vhost threads, if used) are also pinned to dedicated host CPUs that are not used by any guest vCPU, or, if a thread cannot be pinned, its host CPU and scheduling policy are recorded; no other workload runs on the host or on those CPUs during a run. The host load average (`/proc/loadavg`) is recorded before and after each run.
   2. A `host.json` is committed with the results and records: host kernel (`uname -a`) and preemption model, `/proc/cmdline` (for `isolcpus`, `nohz_full`, `rcu_nocbs`), CPU model, CPU frequency governor, SMT state (`/sys/devices/system/cpu/smt/active`), KVM halt-polling (`/sys/module/kvm/parameters/halt_poll_ns`), QEMU version, the QEMU command lines of all guests (`-smp`, `-cpu`, memory) and the pinning map of every guest vCPU, QEMU emulator thread, I/O thread and vhost thread (if used).
   3. Section 6 is never run on shared GitHub-hosted runners (section 7.4).
3. **Claim limit.** Latency measured inside a VM includes host scheduling, KVM exits and halt-polling effects, and host noise can hide even relative differences. Results support only **relative** statements about K3 versus K4 on the same host **[assessment]**. No document, commit message, release note or issue may use the words "hard real-time", "RT-capable", "deterministic" or "bounded latency" for GMTP on the basis of VM data. Only a run on bare metal, on an isolated and tuned host, could support an absolute claim, and that is outside this plan.

## 5. Correctness tests (K1 and K2)

### 5.1 Procedure

1. Boot, load GMTP, run `gmtp_socket_smoke`.
2. Run the W-VM scenarios used for #54 (A, B and C, including C at 2 Mbit/s and the stress variant with the client start stagger cut to 2 ms), at least 10 trials each, on K1 and K2, each with `preempt=full` and with `preempt=lazy` (section 3.1).
3. After every trial, collect the full kernel log of every guest (section 5.2), read `/proc/sys/kernel/tainted` of every guest, and scan the log with the patterns of section 5.3.

### 5.2 Log collection

1. Guests boot **without** `quiet`, with `loglevel=7`, `panic_on_warn=0` (warnings must not stop the run, so that all of them are collected) and a serial console captured to a file on the host, so that a panic message survives the reboot. The scan reads the complete serial log and `dmesg`, not the quiet console.
2. A panic, an oops or a reboot during a trial counts as a **failed trial**, never as noise.
3. `/proc/sys/kernel/tainted` is read at boot (it must be 0 before the test) and after every trial; any non-zero value after the trial fails it. Decode the value with the kernel's tainted-kernels documentation.

### 5.3 Log patterns

A trial fails if any pattern of groups 1 to 5 matches in any guest.

1. Locking: `possible circular locking dependency`, `inconsistent lock state`, `possible recursive locking`, `Invalid wait context`, `BUG: spinlock`, `DEBUG_LOCKS_WARN_ON`.
2. Sleeping or scheduling in atomic context: `BUG: sleeping function called from invalid context`, `BUG: scheduling while atomic`, `BUG: scheduling in a non-blocking section`, `Illegal context switch in RCU`.
3. RCU: `Voluntary context switch within RCU read-side critical section!`, `suspicious RCU usage`, `rcu: INFO: rcu_preempt detected stalls`, `rcu_sched` stall messages.
4. Lockups and hangs: `watchdog: BUG: soft lockup`, `INFO: task .* blocked( in I/O wait)? for more than` (hung task; the optional ` in I/O wait` is printed when the task is in iowait), `BUG: workqueue lockup`.
5. Memory and objects: `BUG: KASAN:`, `ODEBUG:`.
6. Generic warnings: `WARNING: CPU:` with `------------[ cut here ]------------`. A warning counts **against GMTP** when its call trace contains a symbol starting with `gmtp_` or the path `net/gmtp/`; every other match is listed as noise **with a reason** in the report and never silently filtered (a warning that cannot be attributed is treated as a failure until it is).

Known noise lines (for example the `gmtp_set_state` REQUESTING warning described in #54) are listed explicitly in the report with a reason.

### 5.4 Expected signatures per candidate

The same code is expected to be reported differently on the two builds, so the pass rule must cover both. On PREEMPT_RT the softirq count is tracked in `current->softirq_disable_cnt`, not in `preempt_count` (`include/linux/preempt.h`), so a schedule inside a BH section does not print `BUG: scheduling while atomic`; the RT `__local_bh_disable_ip()` takes `rcu_read_lock()` (`kernel/softirq.c`), and `nf_hook()` holds `rcu_read_lock()`; PREEMPT_RCU then warns at the context switch (`kernel/rcu/tree_plugin.h`). This table is derived from code reading, not from a run **[assessment]**; the runs confirm or correct it.

| Candidate (section 2) | K2 (non-RT) expected signature | K1 (RT) expected signature |
| --- | --- | --- |
| 1. `gmtp_inter_wait_ms()` on the hook path | `BUG: scheduling while atomic` | `Voluntary context switch within RCU read-side critical section!` (and possibly `suspicious RCU usage` or a soft-lockup report while it spins) |
| 2. `ucc.c:284` from the hook path | `BUG: scheduling while atomic` | `Voluntary context switch within RCU read-side critical section!` |
| 2. `ucc.c:284` from the timer callback (`ucc.c:220`) | `BUG: scheduling while atomic` | `Voluntary context switch within RCU read-side critical section!` (timer softirq runs in a BH section) |
| 3. #54 channel-join path (`input.c:262`) | none expected after PR #55; `BUG: scheduling while atomic` if it regresses | none expected; `BUG: sleeping function called from invalid context` or `Invalid wait context` if it regresses |
| `output.c:735` (expected-safe) | none | none |

A K1 run that is silent where K2 reports a candidate is **not** evidence that the candidate is safe on RT; a candidate is cleared only when the signature of its own build is absent **and** its code path was exercised (the relay must be shown to have forwarded packets through the hook path and the timer path of candidates 1 and 2 during the trial).

### 5.5 Pass rule

1. **Pass:** zero matches of groups 1 to 5 of section 5.3, no GMTP-attributed match of group 6, `tainted == 0` after every trial, no panic or reboot, across all trials of K1 and K2 in both preemption modes, and every trial delivers to all clients (same success criterion as the campaign).
2. Lockdep stops after the first report. A run that reports must be fixed and **re-run from the start**; a pass is only a full clean run.

## 6. Latency and throughput tests (K3 and K4)

This section is a protocol meant to be fixed before the first measurement: the endpoints, the sample size, the tests, the randomisation and the validity rules below are decided now, and the commit that carries it is the pre-registration. Any change after the first run is recorded as a deviation in section 9.

### 6.1 Tools

1. `cyclictest` from rt-tests, pinned to the release tag `v2.11` (tag object `711978b9a377f97d4b04e8e1a4a91ef412942ebc`, commit `62da2befac98f811af8e56f2b7992fb09faa33d6`); the output of `cyclictest --version` is recorded. The long options below are defined in `src/cyclictest/cyclictest.c` of that tag (`priority` at line 1167, `histogram`, `histfile`, `json`, `smp`, `mlockall`) and documented in its manual page [L6]:

   ```sh
   cyclictest --mlockall --smp --priority=95 --interval=200 --distance=0 \
     --duration=10m --histogram=10000 --histfile=RUN/cyclictest.hist \
     --json=RUN/cyclictest.json --quiet
   ```

   `--histogram=10000` tracks latencies up to 10 000 µs; samples above it are counted in the histogram overflow, which is reported with every run.
2. `rtla timerlat hist` [L7][L8] for per-CPU IRQ and thread latency: `rtla timerlat hist --duration 10m --bucket-size 1 --entries 10000`, output saved to the run directory; `rtla osnoise` [L9] only to attribute an outlier. `rtla` is built from `tools/tracing/rtla` of the **same kernel tree** (same commit) as the kernel under test; its version is recorded.
3. **`cyclictest` and `rtla` never run in the same run**: two measurement tools at real-time priority interfere. `cyclictest` runs are the primary experiment; `rtla timerlat hist` runs are separate runs, in condition C1 only (section 6.4).

### 6.2 Conditions

The measurement tool (`cyclictest` or `rtla`) always runs on the **relay (router) guest** of the W-VM topology, which is the guest that runs GMTP-Inter. The same guest is used in C0 (idle: the tool only, no GMTP load) as in C1 and C2, so that the three conditions are comparable on the same CPUs.

| ID | Load on the measured guest (the relay/router) |
| --- | --- |
| C0 | Idle (only the measurement tool) |
| C1 | GMTP relay forwarding one stream at the campaign rate (2 Mbit/s) to two client guests |
| C2 | GMTP relay forwarding the highest rate the **K4 build of the same preemption mode** sustains without loss, determined once before the comparison and then fixed |

The C2 rate is found, once per preemption mode, by a fixed rate ladder on that K4 build: start at 2 Mbit/s and increase in 1 Mbit/s steps; each step is one 10-minute run (plus the 60 s warm-up) with no measurement tool; the selected rate is the highest step with zero loss at both clients. The ladder, the chosen rate and the loss of each step are recorded in `host.json` and then held fixed for every C2 run of both K3 and K4 in that mode.

C2 is asymmetric by design: its rate is tuned to the baseline, so K3 is tested at a load that K4 just sustains. The question C2 answers is whether the RT build keeps up with that load; its **delivery and throughput results are descriptive only** and are not gated (section 6.5). Its latency results are still primary comparisons (section 6.4).

### 6.3 Run procedure and metrics

1. One **run** is one fresh boot of one kernel (build and preemption mode), the load of its condition started, a fixed **warm-up of 60 s** (nothing measured, nothing kept), then one measurement of 10 minutes with one tool.
2. **Primary endpoint** (per run, `cyclictest`): the maximum scheduling latency over **all CPUs**, that is the maximum of the per-CPU maxima (`--smp` starts one thread and one histogram per CPU). **Secondary endpoints** (per run): the 99th and 99.99th percentile of the histograms of all CPUs summed bucket by bucket.
3. GMTP metrics per run: receiver goodput, delivery ratio, loss, inter-arrival jitter at the clients, relay CPU utilisation.
4. Every run directory contains: the histogram file, the JSON file, the boot log with the `Dynamic Preempt:` line, `/proc/sys/kernel/tainted`, the host load before and after, and the guest `dmesg`.

### 6.4 Design, sample size and decision rules

1. **Design.** Four arms: K3 `full`, K3 `lazy`, K4 `full`, K4 `lazy`; three conditions C0, C1, C2; **10 `cyclictest` runs per arm and condition** (120 runs, about 11 minutes each including warm-up, so about 22 hours of measurement) plus 10 `rtla timerlat hist` runs per arm in C1 (40 runs, about 7 hours). The order is a randomised complete block design: for each condition, each of the 10 blocks contains the four arms in random order. The pseudo-random seed is chosen once, before the first run, written to `os/linux/rt/results/<date>/seed.txt` and committed with the results.
2. **Primary comparisons.** Six: K3 against K4 of the same preemption mode, in each of C0, C1 and C2, on the primary endpoint (per-run maximum over all CPUs). Everything else (percentiles, `rtla`, GMTP metrics) is secondary and descriptive; no claim rests on it.
3. **Inference.** For each primary comparison: the Hodges–Lehmann estimate of the difference of medians (K3 minus K4) with a 95% confidence interval (exact, from the Walsh differences), and an exact two-sided Mann–Whitney test; the six p-values are corrected with Holm's procedure at a family-wise level of 0.05. With 10 runs per arm the smallest exact two-sided p is 2/184 756 (about 1.1 × 10⁻⁵), well below the first Holm threshold 0.05/6 (about 0.0083); with 5 runs it would be 2/252 (about 0.0079), which passes that threshold only if all five runs of one arm lie beyond all five of the other, so the six comparisons would have almost no power.
4. **Allowed statement.** "PREEMPT_RT lowers worst-case scheduling latency under GMTP load in condition X and preemption mode Y" is allowed only if the Holm-adjusted p of that comparison is below 0.05 **and** the whole 95% interval of the Hodges–Lehmann difference lies below zero. Otherwise the report says the difference was not shown. The statement is scoped to the condition, the mode and the VM set-up (section 4.3). The median and interquartile range of every arm are reported as **descriptive** summaries only; they are not used as a decision rule.
5. **Invalid runs.** A run is invalid if any of these holds: a kernel warning, BUG, oops, panic or `tainted != 0` appears during the run; the tool exits non-zero or its histogram or JSON file is missing; a measurement thread collected fewer than 90% of the expected samples (duration divided by interval); the host load average before or after the run exceeds the number of pinned vCPUs by more than 0.5 (section 4.2). Every invalid run is kept, listed with its reason in the report, and replaced by one new run at the end of the same block; more than two invalid runs in one arm stop the experiment for investigation. Invalid runs are never dropped silently, and no valid run is excluded for being an outlier.
6. **Deviations.** Any departure from this section after the first run (number of runs, tool options, exclusions) is listed in section 9 with its reason.

### 6.5 Throughput and the delivery gate

1. Throughput is **reported, not gated**: a lower goodput on K3 is the expected trade-off [L1].
2. A functional regression is gated in C1 only: for each preemption mode, the **median over the 10 C1 runs** of the K3 delivery ratio must be within 1 percentage point of the K4 median (the per-run ratios are all reported). C0 has no GMTP load, and C2 is descriptive because its rate is tuned to K4 (section 6.2).

## 7. CI job (GMTP-CTO, issue #73)

1. Runs on standard GitHub-hosted Linux runners, which are free for public repositories [L10]; KVM is usable on them after adding the runner user to the `kvm` group [L11]. No paid or larger runners.
2. Caches the K1 kernel image keyed on the kernel commit, the GMTP commit and the fragment hashes, and rebuilds only when one of them changes.
3. Boots K1 in QEMU, runs section 5.1 steps 1 to 3 with a reduced number of step-2 trials (for example 2 per scenario, in the default preemption mode), reads the full serial log as required by section 5.2, and fails on any match of the patterns in section 5.3, on `tainted != 0`, and on any panic or reboot.
4. Latency (section 6) is **not** a CI gate and is **never** run on shared runners (section 4.2): they are too noisy for latency numbers **[assessment]**; CI may run a 60-second `cyclictest` smoke test only to prove the tooling works.
5. **Run time and timeout.** The job runs 4 guests with 2 vCPUs each on a runner that has fewer vCPUs than that, so the guests are oversubscribed. Design budget until GMTP-CTO has measured it **[assessment]**: warm path (kernel image from the cache) at most 20 minutes with `timeout-minutes: 45`; the cold kernel build is a separate job with `timeout-minutes: 120`. A trial that exceeds its own timeout counts as failed. The measured times replace these numbers in section 9.

## 8. Acceptance (from #73)

1. No lockdep or sleep-in-atomic warnings across the relay and sender/receiver tests (section 5 pass on K1 and K2).
2. This document updated with the exact kernel configs and the results of sections 5 and 6 (section 9).
3. CI job added to the matrix (section 7).

## 9. Results

Run on 2026-12-02 (America/Maceio) by GMTP-CTO on the patched host tree, with the scripts in `os/linux/rt/` (`build.sh`, `validate.sh`, `scan-dmesg.sh`). **This is a first, partial result: one or two trials per scenario, QEMU software emulation (TCG) on a heavily loaded shared box. It is not the section 5 pass (at least 10 trials per scenario, no unlisted report) and no real-time claim follows from it.**

### 9.1 Versions and host

| Item | Value |
| --- | --- |
| Kernel | `linux/host/linux-net-next-latest`, net-next `45ad84d2800e` (Linux 7.3.0-rc5) plus the GMTP registration patch (IP protocol 100, #59) |
| GMTP | branch `feat/preempt-rt-validation` on top of #59, #67, #68 (see the PR for the exact SHA), including the three fixes of section 9.4 |
| Builds | K1 `rt-debug` and K2 `dyn-debug` built and booted; K3 `rt-perf` and K4 `dyn-perf` only merged and checked (`.config` committed), **not built** |
| Configs | `os/linux/rt/results/2026-12-02/K{1..4}-*.kconfig`: `x86_64_defconfig` + fragments of `os/linux/rt/configs/` + `ci/kernel/gmtp.fragment` (IP multicast, netem, `CONFIG_WERROR` off) |
| Host | 8 vCPU Intel Xeon (a VM itself, host kernel 6.12.113), QEMU 10.0.13, cyclictest 2.60; `/dev/kvm` present but a KVM guest did not produce console output in 95 s, so every run below is TCG. Load average on the box was 20 to 200 from other jobs |
| Topology | the QEMU demo of `app/gstreamer/demo/run-qemu-demo.sh` (server, router with GMTP-Inter, 1 or 2 clients; 2 vCPU, 768 MB guests, 9p root), not the `app/vm-wendell/` W-VM scenarios, and `gmtp_socket_smoke` was not run |

### 9.2 Section 5 correctness runs (dmesg scan)

`os/linux/rt/scan-dmesg.sh` uses the patterns of section 5.3 plus every kernel `WARNING:` and a few RT-specific lines. Known lines are listed in `os/linux/rt/known-noise.txt` with the reason and are still printed.

| Kernel | Trial | Scenario | Delivery | Unlisted dmesg reports |
| --- | --- | --- | --- | --- |
| K1 (RT) | 1 | direct, 1 client | 983/983 datagrams, identical | 0 (1 known boot-time KASAN line, see below) |
| K1 (RT) | 1 | relay, 2 clients | server sent 33 datagrams, clients 12 each: **not delivered** | 0 (1 known `nf_hook_slow` warning, 1 known boot KASAN line) |
| K1 (RT) | 2 | direct, 1 client | 983/983, identical | 0 |
| K1 (RT) | 2 | relay, 2 clients | demo timed out after 600 s (host load 200) | 0 |
| K2 (dynamic) | 1 | direct, 1 client | 983/983, identical | **5**: three `rcu_preempt detected stalls` on the router, one on the server, one `WARNING` in `hrtimer_forward` from `dl_task_timer` (+ 1 known boot KASAN line) |
| K2 (dynamic) | 1 | relay, 2 clients | server 983, clients 704 and 627 datagrams (relay loss) | 0 (1 known `nf_hook_slow` warning) |

Reading of the results **[assessment]**:

1. No lockdep report (circular, inconsistent, recursive), no `Invalid wait context`, no `sleeping function called from invalid context`, no `scheduling while atomic`, no `ODEBUG` and no KASAN report inside GMTP appeared in any of the 6 trials, on RT and on the dynamic baseline. That is encouraging but far short of the 10-trial pass criterion, and the relay scenario barely ran on K1 (33 datagrams), so the relay forwarding path (where the candidates of section 2 are) was exercised very little.
2. The five K2 reports happened while the box had a load average of 40 to 70 and the guests ran under TCG with lockdep and KASAN; the stack of the RCU stalls is the RCU grace-period kthread starved in `schedule_timeout`, and the `hrtimer_forward` warning is in the scheduler's deadline timer. They contain no GMTP frames, but they are **not cleared**: they are the reason K2 does not pass, and the trial must be repeated on an unloaded host or with KVM.
3. One known, not RT-specific bug appears on every relay run on both K1 and K2: `WARNING: net/netfilter/core.c:652 at nf_hook_slow` (see section 9.4, item 4).
4. A boot-time `BUG: KASAN: wild-memory-access in do_raw_spin_lock` appeared in 4 of the 21 guest boots of K1 and K2 at 0.005 to 1.1 s, in `handle_edge_irq` from `identify_cpu`, before GMTP is loaded. It was not reproduced on a kernel without GMTP (not tried), so it is listed in `known-noise.txt` as unconfirmed kernel-core noise.

### 9.3 Section 6 latency

`cyclictest` (10 s on the router guest while the stream ran) was run only to prove the tooling works inside the guest. Under TCG on a loaded host the maximum latencies were 19.4 ms (K1) and 33.5 ms (K2); these numbers are dominated by emulation and host load and **must not be compared or quoted**. K3 and K4 were not built, so sections 6.2 to 6.4 have no data.

### 9.4 Code findings and the minimal fixes made on this branch

Static audit of `gmtp/common` and `gmtp/host` (the `ns3` copy of `proto.c` gets the same change):

1. **`gmtp-inter/ucc.c` `gmtp_inter_delay_cc()`** called `schedule_timeout(delay2)` right after arming a timer, from a netfilter hook or from that timer's softirq handler. A sleep in atomic context: "scheduling while atomic" on a normal kernel, a voluntary sleep inside an RCU read-side section on RT. Fix: keep the sleep only for the ns-3/DCE library build (`IS_ENABLED(CONFIG_LIB)`); on a real kernel the timer already sends the packet.
2. **`gmtp-inter/gmtp-inter.h` `gmtp_inter_wait_ms()`**, called from `gmtp_inter_mcc_delay()` in the `gmtp_inter_data_out` hook path, looped on `schedule_timeout(1)` for up to the whole delay, which is both a sleep in atomic context and a long busy loop in softirq. Fix: on a real kernel it now returns at once (one `pr_warn_once`); the delay itself is therefore not applied on the host kernel, a behaviour change to be re-measured with the MCC evaluation. ns-3 keeps its behaviour.
3. **`print_gmtp_data()`** (`host/` and `ns3/` `proto.c`) used `kmalloc(GFP_KERNEL)` without a NULL check from `gmtp_inter_media_adapt_cc`, which runs in the hook. Fix: `GFP_ATOMIC` and a NULL check.
4. `gmtp_inter_close_out()` used to return `NF_REPEAT` from the `NF_INET_POST_ROUTING` hook (`hook_func_post_routing`) when a relay forwarded CLOSE or RESET; the kernel accepts only DROP, ACCEPT, STOLEN and QUEUE there and printed the `nf_hook_slow` warning (same on RT and non-RT). Issue #71 loops that verdict in the Linux HAL adapter (H6, at most `GMTP_HAL_REPEAT_MAX` times) and drains the buffered-packet queue internally, so `nf_hook_slow()` never sees `NF_REPEAT`.
5. Process-context sleeps judged correct: `gmtp_wait_for_delay`, `gmtp_v4_build_control_sk`, `gmtp_send_close`.
6. Before the fixes, no run was made with `DEBUG_ATOMIC_SLEEP` on the unfixed code, so items 1 to 3 are justified by reading the code (and by the comment in `gmtp-inter.h` itself), not by a captured report. The runs above are with the fixes.

### 9.5 Notes on the fragments of this method (checked on the patched 7.3 tree)

Merged and compared with `olddefconfig` on `45ad84d2800e`; every option of the five fragments survives in K1 to K4, `PREEMPT_RT_NEEDS_BH_LOCK` is unset in K1 and K3, and `x86_64_defconfig` already has 9p, virtio, `DEVTMPFS`, initrd and serial console for the QEMU topology. Tweaks that are needed or recommended:

1. `NET_SCH_NETEM` is not in `gmtp.fragment` and not in the defconfig; the netem profiles of `ci/netem-profiles.env` need it (`ci/kernel/gmtp.fragment` adds it). `IP_MULTICAST` is already set by the defconfig but the relay needs it, so it should be listed in `gmtp.fragment`.
2. **K1 and K3 keep `CONFIG_PREEMPT_DYNAMIC=y`** together with `PREEMPT_RT=y` (boot log: `Dynamic Preempt: lazy`, banner `PREEMPT_{RT,(lazy)}`). The fragments merged in PR #129 now set `PREEMPT_DYNAMIC=y` explicitly in `preempt-rt.fragment`, so the boot parameter `preempt=` works on the RT builds as well. RT locking is compile-time, so the RT results hold. Adding `# CONFIG_PREEMPT_DYNAMIC is not set` instead would give a plain RT build (checked on the earlier fragment: `PREEMPT_RT=y`, `PREEMPT_BUILD=y`, `PREEMPT_LAZY=y`, `PREEMPT_DYNAMIC` unset). The runs in this section used a fragment that left the defconfig default (also `y`).
3. `debug-locking.fragment` makes a 29 MB `bzImage` and a boot of about 5 minutes under TCG; use KVM for CI (`.github/workflows/rt.yml` does) and keep the 600 s demo timeout in mind.
4. `DEBUG_OBJECTS_TIMERS` and `PROVE_LOCKING` change the size of the objects behind the HAL opaque storage of PR #127; see `os/linux/rt/hal-size-probe/`.

### 9.6 CI

`.github/workflows/rt.yml` builds K1 (cached by tree, GMTP and fragment hashes), boots it with KVM on a GitHub-hosted runner, runs `validate.sh` (1 trial per scenario, 30 s cyclictest smoke test) and fails on any unlisted report. It has not run on GitHub yet; the KVM step follows the GitHub runner documentation cited in section 7 and is untested here.

The raw logs, pcaps and build trees of the 2 December 2026 runs, and the small summaries, size tables and as-run configurations recovered from the former GMTP-CTO working folder, are indexed in [os/linux/rt/results/multios-2026-12/README.md](https://github.com/leandromsales/gmtp/blob/main/os/linux/rt/results/multios-2026-12/README.md).

The pre-registered items of the method that this first fill does not yet include (diffconfig reports, `host.json`, `seed.txt`, the 10-run latency protocol of section 6, and measured CI run times) remain open; they belong in a later update of this section.

## References

1. [L1] KernelNewbies, Linux 6.12: <https://kernelnewbies.org/Linux_6.12>
2. [L2] Linux kernel documentation, Real-time preemption: <https://docs.kernel.org/core-api/real-time/index.html>
3. [L3] Linux kernel documentation, How realtime kernels differ: <https://docs.kernel.org/core-api/real-time/differences.html>
4. [L4] Linux kernel documentation, Lock types and their rules: <https://docs.kernel.org/locking/locktypes.html>
5. [L5] rt-tests repository (cyclictest): <https://git.kernel.org/pub/scm/utils/rt-tests/rt-tests.git/>
6. [L6] rt-tests `v2.11`, `cyclictest.8` manual page (options `--histogram`, `--histfile`, `--json`, `--smp`): <https://git.kernel.org/pub/scm/utils/rt-tests/rt-tests.git/tree/src/cyclictest/cyclictest.8?h=v2.11>
7. [L7] Linux kernel documentation, rtla-timerlat: <https://docs.kernel.org/tools/rtla/rtla-timerlat.html>
8. [L8] Linux kernel documentation, Timerlat tracer: <https://docs.kernel.org/trace/timerlat-tracer.html>
9. [L9] Linux kernel documentation, osnoise tracer: <https://docs.kernel.org/trace/osnoise-tracer.html>
10. [L10] GitHub Docs, GitHub Actions billing: <https://docs.github.com/en/billing/managing-billing-for-your-products/managing-billing-for-github-actions/about-billing-for-github-actions>
11. [L11] GitHub Changelog, Hardware accelerated Android virtualization on Actions (KVM on 2-vCPU Linux runners), 2 April 2024: <https://github.blog/changelog/2024-04-02-github-actions-hardware-accelerated-android-virtualization-now-available/>
12. [L12] Linux kernel documentation, Runtime locking correctness validator (lockdep): <https://docs.kernel.org/locking/lockdep-design.html>
13. [L13] Linux kernel documentation, Kernel Address Sanitizer (KASAN): <https://docs.kernel.org/dev-tools/kasan.html>
