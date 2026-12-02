# GMTP-over-UDP golden vectors

Test vectors for `docs/spec/gmtp-over-udp.md` (issue #62), for the shared-core tests of #67.

| File | What it is |
| --- | --- |
| `vectors.json` | 47 vectors: two per GMTP packet type (21 types) plus five GMTP-UDP control messages. Each has the decoded fields, the native IP payload (`native_ip_payload_hex`) and the GMTP-UDP datagram payload (`udp_payload_hex`). Generated; do not edit. |
| `gen_vectors.c` | Builds the inner bytes with the real kernel uapi structs (`linux/patches/host-linux-net-next-latest/include/uapi/linux/gmtp.h`), assigning fields the way `gmtp/common/net/gmtp/output.c` does, then adds the shim. Refuses to run on a big-endian host. |
| `shim/linux/types.h` | Stand-in for `<linux/types.h>` so the uapi header compiles in user space. |
| `check_vectors.py` | Independent checker: re-encodes every vector from the spec tables only (no structs), compares with the struct bytes, validates shim and inner packet, verifies checksums, and checks coverage. |
| `regen.sh` | Builds the generator, runs the checker, writes `vectors.json`. `regen.sh --check` fails if `vectors.json` is out of date (use this in CI). |

Requirements: a C11 compiler on a little-endian host (x86-64 or AArch64) and Python 3.

```sh
tests/vectors/gmtp-over-udp/regen.sh --check
```
