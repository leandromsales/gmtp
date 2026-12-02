# os/linux/rt

PREEMPT_RT validation assets for GMTP (issue #73). The method, build matrix, pass criteria and results live in `docs/platforms/linux-rt.md`.

| Path | Contents |
| --- | --- |
| `configs/gmtp.fragment` | GMTP options common to every build |
| `configs/preempt-rt.fragment` | `CONFIG_PREEMPT_RT=y` (with `EXPERT` and `PREEMPT_DYNAMIC`), `PREEMPT_RT_NEEDS_BH_LOCK` off |
| `configs/preempt-dynamic.fragment` | Non-RT baseline (`PREEMPT_DYNAMIC` and `EXPERT`, booted with `preempt=full` or `preempt=lazy`; the RT builds are booted the same way) |
| `configs/debug-locking.fragment` | lockdep, raw-lock nesting, sleep-in-atomic, debug objects (timers, work), soft-lockup, hung-task and workqueue watchdogs, KASAN (correctness builds only) |
| `configs/latency-tracing.fragment` | timerlat and osnoise tracers for `rtla` (performance builds) |
| `scripts/merge-configs.sh` | Builds K1 to K4 from a patched kernel tree, checks that every requested option survived `olddefconfig`, writes the two `diffconfig` reports |
| `audit/count-live.py` | Static-audit counts of `docs/platforms/linux-rt.md` section 2 (live code only, symlinks skipped) |

Fragments use the `.fragment` suffix because the repository `.gitignore` ignores `*.config`.

Build and check all four configurations in one step:

```sh
os/linux/rt/scripts/merge-configs.sh linux/host/linux-net-next-latest /tmp/rt-configs
```

Build one configuration, for example K1 `rt-debug`, from the patched host tree:

```sh
cd linux/host/linux-net-next-latest
make O=../build-rt-debug x86_64_defconfig
./scripts/kconfig/merge_config.sh -m -O ../build-rt-debug ../build-rt-debug/.config \
  ../../../os/linux/rt/configs/gmtp.fragment \
  ../../../os/linux/rt/configs/preempt-rt.fragment \
  ../../../os/linux/rt/configs/debug-locking.fragment
make O=../build-rt-debug olddefconfig
make O=../build-rt-debug -j"$(nproc)" bzImage
```

Scripts (GMTP-CTO, #73):

| Path | Contents |
| --- | --- |
| `build.sh K1..K4` | builds one kernel of the matrix through `ci/kernel-build.sh` |
| `validate.sh --kernel bzImage` | runs the QEMU demo (direct and relay), optional `cyclictest`, scans the guest dmesg |
| `scan-dmesg.sh FILE...` | the dmesg patterns of section 5.3; known lines come from `known-noise.txt` and are still printed |
| `hal-size-probe/run.sh KOBJ` | sizes of `timer_list`, `spinlock_t`, ... for a configured build (HAL opaque storage of PR #127) |
| `results/<date>/` | the `.config` of each build and the scan results (section 9) |

The CI job is `.github/workflows/rt.yml`.
