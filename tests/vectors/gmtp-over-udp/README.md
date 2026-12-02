# GMTP-over-UDP golden vectors

Test vectors for `docs/spec/gmtp-over-udp.md` (issue #62), for the shared-core tests of #67.

| File | What it is |
| --- | --- |
| `vectors.json` | 200 vectors in six classes: 41 positive (two per GMTP packet type for the 17 types today's endpoints implement, plus 7 GMTP-UDP control messages), 8 conditional (types 2, 11, 12, 13: well-formed, `expect` `accept`, plus `expect_if_unimplemented` = discard by P7), 7 legacy (version-0 packets as the kernel builders emit them, with the gateway-normalized form), 18 boundary, 99 negative (every receive rule id S1..S10, O1..O7, P1..P6, O5, A1, R1 and each sub-condition of the multi-condition rules) and 27 scenario (relay forwarding with per-hop options stripped, unicast-tree rewrite, reporter bootstrap with entry expiry and capacity, client side of the bootstrap: ACCEPT (confirmed by the first CHANNEL ACK), REJECT, no answer, and ACCEPT after give-up; each with the state and the exact expected output; B1 is covered here). Each vector has `class`, `expect` (`accept`/`discard`), `rule` for discards, `udp_payload_hex`, and, where it applies, the decoded fields, `native_ip_payload_hex` and a `context` (role and relay handle table). Generated; do not edit. |
| `gen_vectors.c` | Builds the inner bytes with the real kernel uapi structs (`linux/patches/host-linux-net-next-latest/include/uapi/linux/gmtp.h`), assigning fields the way `gmtp/common/net/gmtp/output.c` does, then adds the shim. Refuses to run on a big-endian host. |
| `shim/linux/types.h` | Stand-in for `<linux/types.h>` so the uapi header compiles in user space. |
| `check_vectors.py` | Independent checker: runs the receive procedure of spec section 4.4 (all 27 rule ids, role-aware) on every vector and checks `expect`/`rule`; re-encodes every vector with decoded fields from the spec tables only (no structs) and compares with the struct bytes; models the relay rewrite, the unicast-tree rewrite, the reporter bootstrap and the client side of the bootstrap (spec 8.4, 8.5) and compares them byte for byte with the scenario vectors; checks the gateway form of legacy vectors, coverage (2 vectors per type; a vector for each rule id: 25 negative, P7 conditional, B1 scenario) and counts. Two mutation tests on the vectors: (1) every single-bit flip of the first 96 and the last 8 octets of every accepted datagram, with the checksum unchanged, is discarded (mostly by the Shim Checksum at S8, so this shows only that no accepted datagram survives a bit error); (2) with the checksum recomputed, flips of shim octets 0, 1, 2, 4 and 5 are discarded by the rule that the shim table predicts. It also checks `check_reply` against a correct reply and 12 deviating ones. |
| `mutate_checker.py` | Mutation test of the vectors: mutates the models in `check_vectors.py` one AST node at a time (comparison, and/or, `not`, integer +-1; 518 mutants) and runs the checker on `vectors.json`. 503 are killed; the 15 survivors are equivalent mutants listed with their reasons in `mutation_survivors.txt`. `mutate_checker.py --check` fails on an unlisted survivor or a stale entry. About a minute; not part of `regen.sh`. |
| `mutation_survivors.txt` | The equivalent mutants that `mutate_checker.py` reports as alive, each with the reason. |
| `regen.sh` | Builds the generator, runs the checker, writes `vectors.json`. `regen.sh --check` fails if `vectors.json` is out of date (use this in CI). |

Requirements: a C11 compiler on a little-endian host (x86-64 or AArch64) and Python 3. `regen.sh` uses `$CC` (default `cc`); CI should run it with both `CC=gcc` and `CC=clang`.

```sh
CC=gcc   tests/vectors/gmtp-over-udp/regen.sh --check
CC=clang tests/vectors/gmtp-over-udp/regen.sh --check
python3 tests/vectors/gmtp-over-udp/mutate_checker.py --check   # optional, about a minute
```
