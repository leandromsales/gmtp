# GMTP HAL contract

`include/gmtp_hal.h` is the only interface between the portable GMTP core (`core/`, `transport/udp/`) and an operating system. Its meaning is specified in `docs/architecture/multi-os.md` (ADR-0001), section 6. Read that section before changing anything here.

| Path | What it is |
| --- | --- |
| `include/gmtp_hal.h` | HAL contract, version `GMTP_HAL_VERSION_MAJOR.MINOR` |
| `mock/` | Reference mock (hosted C11, deterministic, checks the contract) used by every core unit test |
| `Makefile` | `make -C hal check`: standalone freestanding header compile (GCC and Clang), mock tests with ASan/UBSan, CI guard rules |

Rules:

1. Implementations of the contract do not live here. They go in `os/<os>/<flavour>/hal/` or `lib/libgmtp/backends/<api>/` (ADR section 4.2).
2. Any change to `gmtp_hal.h` updates ADR section 6, the mock and `tests/unit/hal/test_hal_mock.c` in the same PR. It also bumps the minor version (additions) or the major version (semantic changes).
3. `gmtp_hal.h` must keep compiling with `-std=c11 -ffreestanding -Wall -Wextra -Werror -pedantic` and may include only the headers allowed by rule R2 (`tests/ci/check-core-hygiene.sh`).
4. Every file starts with `SPDX-License-Identifier: GPL-2.0-only` until Leandro's licence decision on #92 says otherwise.
