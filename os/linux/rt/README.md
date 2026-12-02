# os/linux/rt

PREEMPT_RT validation assets for GMTP (issue #73). The method, build matrix, pass criteria and results live in `docs/platforms/linux-rt.md`.

| Path | Contents |
| --- | --- |
| `configs/gmtp.fragment` | GMTP options common to every build |
| `configs/preempt-rt.fragment` | `CONFIG_PREEMPT_RT=y` (with `EXPERT`), `PREEMPT_RT_NEEDS_BH_LOCK` off |
| `configs/preempt-dynamic.fragment` | Non-RT baseline (`PREEMPT_DYNAMIC`, booted with `preempt=full` or `preempt=lazy`) |
| `configs/debug-locking.fragment` | lockdep, raw-lock nesting, sleep-in-atomic, debug objects, KASAN (correctness builds only) |
| `configs/latency-tracing.fragment` | timerlat and osnoise tracers for `rtla` (performance builds) |

Fragments use the `.fragment` suffix because the repository `.gitignore` ignores `*.config`.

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

Test scripts and the CI job are added by GMTP-CTO under this folder as part of #73.
