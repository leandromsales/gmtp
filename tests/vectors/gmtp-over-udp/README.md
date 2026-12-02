# GMTP-over-UDP golden vectors

Test vectors for `docs/spec/gmtp-over-udp.md` (issue #62), for the shared-core tests of #67.

| File | What it is |
| --- | --- |
| `vectors.json` | 179 vectors in six classes: 41 positive (two per GMTP packet type for the 17 types today's endpoints implement, plus 7 GMTP-UDP control messages), 8 conditional (types 2, 11, 12, 13: well-formed, `expect` `accept`, plus `expect_if_unimplemented` = discard by P7), 7 legacy (version-0 packets as the kernel builders emit them, with the gateway-normalized form), 17 boundary, 90 negative (every receive rule id S1..S10, O1..O7, P1..P6, O5, A1, R1 and each sub-condition of the multi-condition rules) and 16 scenario (relay forwarding with per-hop options stripped, unicast-tree rewrite, reporter bootstrap, each with the state and the exact expected output datagram; B1 is covered here). Each vector has `class`, `expect` (`accept`/`discard`), `rule` for discards, `udp_payload_hex`, and, where it applies, the decoded fields, `native_ip_payload_hex` and a `context` (role and relay handle table). Generated; do not edit. |
| `gen_vectors.c` | Builds the inner bytes with the real kernel uapi structs (`linux/patches/host-linux-net-next-latest/include/uapi/linux/gmtp.h`), assigning fields the way `gmtp/common/net/gmtp/output.c` does, then adds the shim. Refuses to run on a big-endian host. |
| `shim/linux/types.h` | Stand-in for `<linux/types.h>` so the uapi header compiles in user space. |
| `check_vectors.py` | Independent checker: runs the receive procedure of spec section 4.4 (all 27 rule ids, role-aware) on every vector and checks `expect`/`rule`; re-encodes every vector with decoded fields from the spec tables only (no structs) and compares with the struct bytes; models the relay rewrite, the unicast-tree rewrite and the reporter bootstrap of spec 8.4 and 8.5 and compares them byte for byte with the scenario vectors; checks the gateway form of legacy vectors, coverage (2 vectors per type, a negative, scenario or conditional vector per rule id) and counts. Two mutation tests: (1) every single-bit flip of the shim, first inner octets and last 8 octets of every accepted vector is discarded (this is mostly the Shim Checksum at S8, so it shows only that no accepted datagram survives a bit error); (2) with the checksum recomputed, flips of shim octets 0, 1, 2, 4 and 5 are discarded by the rule that the shim table predicts. |
| `regen.sh` | Builds the generator, runs the checker, writes `vectors.json`. `regen.sh --check` fails if `vectors.json` is out of date (use this in CI). |

Requirements: a C11 compiler on a little-endian host (x86-64 or AArch64) and Python 3. `regen.sh` uses `$CC` (default `cc`); CI should run it with both `CC=gcc` and `CC=clang`.

```sh
CC=gcc   tests/vectors/gmtp-over-udp/regen.sh --check
CC=clang tests/vectors/gmtp-over-udp/regen.sh --check
```
