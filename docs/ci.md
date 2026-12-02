# Continuous integration (#68)

GMTP CI runs on GitHub Actions with **GitHub-hosted runners only**. The
repository is public, so standard hosted runners (Linux, Windows, macOS)
and artifact storage within the free quota cost **US$0**. Nothing in CI
uses larger (paid) runners, self-hosted machines, AWS or any other cloud
account. Changing that needs Leandro's approval in his own words.

## Workflows

| Workflow | When | What |
| --- | --- | --- |
| `.github/workflows/ci.yml` | push to `main`, pull requests touching code, manual | The PR gate, below |
| `.github/workflows/nightly.yml` | daily 03:17 America/Maceio, manual | 60-min fuzzing, kernels with IP protocol 100 and 254, interop with netem profiles |
| `.github/workflows/rt.yml` | PRs touching `gmtp/`, kernel patches or `os/linux/rt/`; Mondays; manual | PREEMPT_RT K1 kernel (lockdep, sleep-in-atomic, KASAN), QEMU demo with KVM, dmesg scan (#73) |
| `.github/workflows/usage-report.yml` | 1st of the month, manual | Read-only summary of last month's run minutes and cache size |

### `ci.yml` jobs

| Job | Runner | Checks |
| --- | --- | --- |
| `guards` | ubuntu-24.04 | `ci/guards.sh`: `ci/check-ipproto.sh` (#59), shellcheck, actionlint, Python syntax, `tests/vectors/gmtp-over-udp/regen.sh --check` (#62, once PR #125 is merged), `tests/ci/check-core-hygiene.sh` (#60, once PR #127 is merged) |
| `tests-linux` | ubuntu-24.04 | `tests/` with gcc and clang, each plain, ASan+UBSan and TSan (includes `libgmtp` and `relayd` loopback tests) |
| `tests-cross` | ubuntu-24.04 | i686, aarch64 and big-endian s390x under qemu-user |
| `tests-windows` | windows-2022 | MSVC and ClangCL, `/W4 /WX`; sparse checkout of `tests`, `hal`, `core`, `transport`, `lib`, `relayd` and the kernel uapi headers; HAL header, mock and mock tests with `cl /std:c11 /W4 /WX` once `hal/` exists |
| `tests-macos` | macos-15 | Apple clang arm64 with ASan+UBSan; `make -C hal test` once `hal/` exists |
| `tests-freebsd` | ubuntu-24.04 + FreeBSD 14.2 VM (`vmactions/freebsd-vm`) | `tests/` on FreeBSD |
| `build-android-embedded` | ubuntu-24.04 | Android NDK arm64-v8a compile only; `gmtp_wire.c` and `gmtp_hal.h` freestanding for Cortex-M4 |
| `hal` | ubuntu-24.04 | `make -C hal check` (header-check, mock tests with ASan/UBSan, hygiene) once PR #127 is merged; passes with "nothing to check" before |
| `fuzz` | ubuntu-24.04 | libFuzzer + ASan/UBSan on the wire parser: 120 s on PRs, 600 s on `main` |
| `coverage` | ubuntu-24.04 | gcov line coverage of the codec, gate 90% |
| `kernel` | ubuntu-24.04 | `ci/kernel-build.sh`: x86_64 bzImage with IP protocol 100 and with 254 (`ci/kernel/ipproto-254.fragment`), `net/gmtp` for arm64 and i386 (defconfig); warnings listed in the job summary |
| `gstreamer-plugin` | ubuntu-24.04, macos-15, windows-2022, FreeBSD 14 VM | Autotools kernel-only plugin with `-Werror` on Linux; Meson plugin (libgmtp, and the kernel backend on Linux) plus `gst-inspect-1.0 gmtp` and the GMTP-over-UDP loopback test on every desktop OS |
| `interop` | ubuntu-24.04 | `ci/interop.sh`: the QEMU GStreamer demo (TCG) on the protocol-100 bzImage, direct (gating) and relay with 2 clients (reported, not gating, until the relay loss follow-ups of PR #57 are fixed); Markdown table in the job summary and as a PR comment on same-repository PRs |

Guards for files that are not on `main` yet are explicit: `ci/guards.sh`
skips a check whose script does not exist and says so; the Windows,
macOS and embedded HAL steps use `if: hashFiles(...)`. Nothing has to be
edited when PR #125 or PR #127 merges.

The pinned host kernel tree (`linux/checkout-trees.sh`) is cached by
`actions/cache` keyed on the checkout script and the registration
patches. Artifacts (bzImage, interop pcaps and logs, fuzz crashes) are
kept 7 days (3 for nightly kernels).

## Running the same checks locally

```sh
bash ci/guards.sh
cmake -S tests -B out/tests && cmake --build out/tests && ctest --test-dir out/tests
bash tests/scripts/run-sanitizers.sh
bash tests/scripts/run-cross.sh
bash tests/scripts/run-fuzz.sh 120
bash tests/scripts/coverage.sh 90
bash ci/kernel-build.sh --arch x86_64 --target bzImage --out out/k
bash ci/interop.sh --kernel out/k/arch/x86/boot/bzImage --relay off --clients 1
bash ci/interop.sh --kernel out/k/arch/x86/boot/bzImage --netem access
```

`ci/netem-profiles.env` holds the link profiles (`clean`, `backbone`,
`access`, `lossy`); `run-qemu-demo.sh` applies them on the router with
`tc qdisc ... netem` through `NETEM_A` (server side) and `NETEM_B`
(client side). Kernels built by `ci/kernel-build.sh` include
`CONFIG_NET_SCH_NETEM` (`ci/kernel/gmtp.fragment`).

## Budget

Approximate job minutes per PR run: guards 1, tests-linux 6 x 2,
cross 5, Windows 2 x 6, macOS 4, FreeBSD 8, Android/embedded 4, hal 1,
fuzz 4, coverage 2, kernel 4 x 25-50, gstreamer 3 (Linux) + ~8 (macOS) + ~10 (Windows) + ~8 (FreeBSD), interop 2 x 15.
About 3-4 runner-hours per PR, all on free hosted runners. The nightly
adds about 4 hours. `usage-report.yml` shows the real numbers each month.

## Required checks (recommendation only)

Branch protection is Leandro's call; CI does not change it. Suggested
required checks for `main`: `guards`, `tests-linux`, `tests-cross`,
`tests-windows`, `tests-macos`, `hal`, `coverage`, `kernel`,
`gstreamer-plugin`, and `interop` with relay off. Keep `tests-freebsd`,
`fuzz` and the relay interop informative until they have been stable for
a few weeks. Because `ci.yml` has a `paths` filter, a docs-only PR does not
run it; if checks become required, either drop the filter or add a small
always-run workflow that reports success for docs-only changes.
