# GMTP test suite (shared core)

Issue #67. Portable tests for the GMTP wire format, meant to run unchanged
on every OS and compiler of the multi-OS program (#58), and in CI (#68).

| Path | What it is |
| --- | --- |
| `harness/gmtp_test.h` | Header-only C99 test harness: no allocation, output through `printf` or a `GMTP_TEST_PUTS` hook, so it also runs in freestanding and RTOS images |
| `support/gmtp_wire.h` | Compatibility include of `core/include/gmtp/wire.h` (the Profile 1 codec lives in `core/` since #61) |
| `unit/test_wire.c` | Unit tests: field packing, all 21 types round trip, the #7 bounds rules, 69-relay lists, checksum |
| `unit/test_vectors.c` | Golden vectors captured from the kernel (`vectors/`): decode, byte-exact rebuild, 254 -> 100 rewrite |
| `unit/test_kernel_layout.c` | Compiles the kernel uapi header and checks sizes and bit-field bytes against the codec |
| `fuzz/fuzz_wire.c` | libFuzzer/AFL++ target for the parser (round-trip and bounds properties) |
| `fuzz/standalone_main.c` | Mutation driver for the same target on compilers without libFuzzer |
| `fuzz/fuzz_udp.c` | libFuzzer/AFL++ target for `gmtp_udp_receive()` |
| `unit/test_fsm.c` | Client, server and relay state-machine transitions |
| `unit/test_cc.c` | GMTP-MCC equation and GMTP-UCC rate update |
| `unit/test_relay.c`, `unit/test_core.c` | Flow/client tables (IPv4 and IPv6 keys), election, and `gmtp_core_create` (HAL mock) |
| `unit/test_addr.c` | Dual-stack addresses, v4-mapped unmapping, org-local multicast, IPv4/IPv6 UDP checksums, ADDR6/TARGET/ORIGIN, channel tables (#63) |
| `unit/test_udp.c`, `tools/check-udp-core.py` | GMTP-over-UDP Profile 1 receive procedure against all 200 golden vectors |
| `vectors/` | Golden vectors and their provenance, plus the wire-format notes |
| `cmake/*.cmake` | Cross toolchains for i686, aarch64 and big-endian s390x under qemu-user |
| `scripts/` | `run-sanitizers.sh`, `run-cross.sh`, `run-fuzz.sh`, `coverage.sh` |
| `tools/extract-vectors.py` | Extracts vectors from pcap captures |

## Run

```sh
cmake -S tests -B out/tests && cmake --build out/tests -j
ctest --test-dir out/tests --output-on-failure

tests/scripts/run-sanitizers.sh   # gcc and clang x {plain, ASan+UBSan, TSan}
tests/scripts/run-cross.sh        # i686, aarch64, s390x (big-endian) via qemu-user
tests/scripts/run-fuzz.sh 600     # libFuzzer, 10 minutes (per-PR budget)
tests/scripts/coverage.sh 90      # line coverage of the codec, minimum 90 %
```

Debian/Ubuntu packages: `cmake gcc clang qemu-user-static
gcc-i686-linux-gnu gcc-aarch64-linux-gnu gcc-s390x-linux-gnu` (with the
matching `libc6-dev-*-cross`). On Windows: `cmake -S tests -B out` with
MSVC or ClangCL; the kernel layout test reports "skipped" there.

`kernel.layout_bytes` is skipped on big-endian targets by design: it
prints how the kernel struct differs from the wire (see
`vectors/README.md`).

## libgmtp (#64)

`test_libgmtp` (linked against `lib/libgmtp`) runs as part of this
CMake project on every hosted runner:

- `libgmtp.api` — version, sockopts, error strings
- `libgmtp.loopback_v4` — live 127.0.0.1 REQUEST/REQUESTNOTIFY/DATA
- `libgmtp.loopback_v6` — the same over ::1 (skipped when IPv6 is down)
- `libgmtp.mcast_v4` — join/leave 239.192.0.1 (skipped when unsupported)
- `libgmtp.ipv6_only_netns` — Linux-only; skipped without `CLONE_NEWNET`

Kernel interop through the UDP gateway is issue #65. See
[`docs/platforms/libgmtp.md`](../docs/platforms/libgmtp.md).

## Scope and what waits on other issues

- The harness is self-contained instead of Unity/CMocka so it needs no
  vendored code; its macros map one to one to Unity's if #60 picks Unity.
- Golden vectors from the UDP specification (#62) are in `vectors/gmtp-over-udp/`
  and are exercised by both the inner-packet codec and `gmtp_udp_receive()`.
- Results recorded on 2 Dec 2026 (x86_64 Debian 13, GCC 14.2, Clang 19):
  all tests pass with GCC and Clang, plain, ASan+UBSan and TSan; i686,
  aarch64 and s390x pass under qemu-user (s390x skips `layout_bytes`);
  codec line coverage 97.8 %; libFuzzer ran more than 10 minutes with no
  crash.
