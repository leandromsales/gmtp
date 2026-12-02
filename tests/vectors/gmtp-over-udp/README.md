# GMTP-over-UDP golden vectors

Test vectors for `docs/spec/gmtp-over-udp.md` (issue #62), for the shared-core tests of #67.

| File | What it is |
| --- | --- |
| `vectors.json` | 111 vectors in four classes: 49 positive (two per GMTP packet type for all 21 types, plus 7 GMTP-UDP control messages), 6 legacy (version-0 packets as the kernel builders emit them, with the gateway-normalized form), 11 boundary and 45 negative (at least one per receive rule id S1..S10, O1..O6, P1..P7, A1). Each vector has `class`, `expect` (`accept`/`discard`), `rule` for discards, `udp_payload_hex`, and, where it applies, the decoded fields and `native_ip_payload_hex`. Generated; do not edit. |
| `gen_vectors.c` | Builds the inner bytes with the real kernel uapi structs (`linux/patches/host-linux-net-next-latest/include/uapi/linux/gmtp.h`), assigning fields the way `gmtp/common/net/gmtp/output.c` does, then adds the shim. Refuses to run on a big-endian host. |
| `shim/linux/types.h` | Stand-in for `<linux/types.h>` so the uapi header compiles in user space. |
| `check_vectors.py` | Independent checker: runs the receive procedure of spec section 4.4 on every vector and checks `expect`/`rule`; re-encodes every vector with decoded fields from the spec tables only (no structs) and compares with the struct bytes; checks the gateway form of legacy vectors, coverage (2 positive vectors per type, 1 negative per rule id) and counts; and checks that every single-bit flip of the shim, first inner octets and last 8 octets of every accepted vector is discarded. |
| `regen.sh` | Builds the generator, runs the checker, writes `vectors.json`. `regen.sh --check` fails if `vectors.json` is out of date (use this in CI). |

Requirements: a C11 compiler on a little-endian host (x86-64 or AArch64) and Python 3. `regen.sh` uses `$CC` (default `cc`); CI should run it with both `CC=gcc` and `CC=clang`.

```sh
CC=gcc   tests/vectors/gmtp-over-udp/regen.sh --check
CC=clang tests/vectors/gmtp-over-udp/regen.sh --check
```
