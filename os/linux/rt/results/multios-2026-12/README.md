# Multi-OS evidence snapshot (2 December 2026)

This folder keeps the small, reproducible part of the multi-OS working directory of the former GMTP-CTO bot (`/workspace/gmtp-cto/multios-work`). That folder was archived on 2 January 2027 and its loose files were reviewed on the same day. The files here support [docs/platforms/linux-rt.md](https://github.com/leandromsales/gmtp/blob/main/docs/platforms/linux-rt.md), issue [#173](https://github.com/leandromsales/gmtp/issues/173) (PREEMPT_RT follow-up) and issue [#172](https://github.com/leandromsales/gmtp/issues/172) (multi-host test).

The runs are from 2 December 2026 (America/Maceio), on Linux 7.3.0-rc5 (`linux/host/linux-net-next-latest`, net-next `45ad84d2800e`, plus the GMTP patches), under QEMU TCG. They are raw evidence of that day. Where a file here differs from the version committed later under [`os/linux/rt/`](https://github.com/leandromsales/gmtp/tree/main/os/linux/rt), the committed version is the maintained one; the copy here is the earlier state that was actually run.

## Raw logs and captures

The full raw material, including console logs, pcaps, initramfs images, clips, kernel build trees and the complete build logs, is in the section bucket:

`s3://bot-gmtp-957069781364/workspace/evidence/multios-2026-12/`

It contains `rt-runs/`, `rtcfg/`, `halprobe/`, `qemu-runs/`, the `kbuild-*.log` and `rt-*.log` files, `ci-interop-direct.log`, `qemu-p100-direct.log` and `qemu-p100-relay.log`. `SHA256SUMS` in that prefix lists every file (19417 files, verified after the copy). Binary captures and build outputs are not stored in git.

## What each set shows

| Path here | What it is | What it supports |
| --- | --- | --- |
| `halprobe/sizes.txt`, `halprobe/sizes-rt.txt` | Sizes in bytes of `timer_list`, `spinlock_t`, `rwlock_t`, `work_struct`, `delayed_work`, `mutex`, `hrtimer`, `raw_spinlock_t` and `socket_lock_t` for the base, lockdep, RT, RT+lockdep and RT worst-case configurations. On PREEMPT_RT with lockdep, `socket_lock_t` reaches 320 bytes, and 360 bytes in the worst case, above the 128-byte opaque storage of the HAL. | The note in linux-rt.md section 9.5 item 4 and the HAL storage of PR #127. These tables were not committed before. |
| `halprobe/fragments/` | The four config fragments used by the size probe (`mod`, `rt`, `lockdep`, `worst`). | Reproducing the size tables. |
| `halprobe/run-snapshot.sh` | The probe script as it was run, with the paths of the old working folder. The maintained script is [`os/linux/rt/hal-size-probe/run.sh`](https://github.com/leandromsales/gmtp/blob/main/os/linux/rt/hal-size-probe/run.sh); `probe.c` and `Kbuild` are identical in both. | Provenance of the size tables. |
| `rtcfg/fragments-as-run/` | The RT fragments as they were merged for the runs. `gmtp.fragment` and `latency-tracing.fragment` are identical to `os/linux/rt/configs/`; `preempt-rt.fragment`, `preempt-dynamic.fragment` and `debug-locking.fragment` are the earlier versions, before the PR #129 tweaks described in linux-rt.md section 9.5. | Which configuration the section 9 runs used. |
| `rtcfg/nodyn.fragment` | `# CONFIG_PREEMPT_DYNAMIC is not set`, used for the K1b check of a plain RT build (linux-rt.md section 9.5 item 2). | That check. |
| `rtcfg/K1-as-run.kconfig`, `rtcfg/K2-as-run.kconfig`, `rtcfg/K1b-nodyn-as-run.kconfig` | The merged `.config` of K1 and K2 as built for the runs, and of K1b. They differ from the committed `K1-rt-debug.kconfig` and `K2-dyn-debug.kconfig`, which were regenerated later with the updated fragments. K3 and K4 of the snapshot are byte-identical to the committed files and are only in the bucket. | The exact configuration of the recorded runs. |
| `rt-runs/<K>/` | Per-trial `summary.md` and `summary.json` of the QEMU demo (delivery, identical bytes, decode errors, packet counts by GMTP type) and the dmesg scan as printed during the run (`*-scan-as-run.txt`). The trial tables `results.md` are already committed as `os/linux/rt/results/2026-12-02/K*-tcg-run*.md`. The committed scans were re-run later with the known-noise list, so some lines marked `REPORT` here are marked `known` there. | linux-rt.md section 9.2. |
| `qemu-runs/` | `ci-summary.md` and the summaries of the interop run on IP protocol 100 with the relay off (981 datagrams, identical, 0 decode errors), plus the JSON summaries of the protocol-100 runs with the relay off (982 datagrams, identical) and with the relay on and 2 clients (relay loss, not identical). | Interop evidence for #172 and for the GStreamer demo. |
| `kbuild/` | Build logs renamed from `.log` to `.txt` because `*.log` is gitignored. `kbuild-K1.txt`, `kbuild-K2.txt`, `kbuild-arm64.txt` and `kbuild-i386.txt` are the short result lines: K1 and K2 x86_64, arm64 and i386 built with 0 errors in `net/gmtp`. `kbuild-100.txt` and `kbuild-254.txt` are the full x86_64 build logs for IP protocol 100 and for the experimental 254. The `rt-*.txt` files are the exit status of the RT validation and KVM attempts, and the `qemu-p100-*.txt` and `ci-interop-direct.txt` files are the demo logs with their JSON summaries. | Build coverage across architectures and both protocol numbers. |

## Not included

`multios-work/ccid2-draft/`, `drafts-71/`, `fuzz-600/`, `out-tests-71/` and `ktree/` were not part of this evidence set. `ccid2-draft` was superseded by the CCID2 already on `main`.
