# GMTP HAL contract

`include/gmtp_hal.h` is the only interface between the portable GMTP core (`core/`, `transport/udp/`) and an operating system. Its meaning is specified in `docs/architecture/multi-os.md` (ADR-0001), section 6. Read that section before changing anything here.

| Path | What it is |
| --- | --- |
| `include/gmtp_hal.h` | HAL contract, version `GMTP_HAL_VERSION_MAJOR.MINOR` (now 0.2) |
| `mock/` | Reference mock (hosted C11, deterministic, checks the contract) used by every core unit test |
| `Makefile` | `make -C hal check` = `header-check` (C11 freestanding, `-nostdinc` with `tests/ci/env_stub.h`, C++11 `-pedantic -Werror`), `test` (mock tests with ASan/UBSan, once per compiler), `hygiene` (`tests/ci/check-core-hygiene.sh`) and `hygiene-selftest` (`tests/ci/hygiene-selftest.sh` on `tests/ci/fixtures/hygiene/`), with GCC and Clang. `CCS=` and `CXXS=` select the compilers. `make -C hal mutation` (not part of `check`) removes each `violation()` of the mock in turn and fails if `tests/unit/hal/test_hal_mock.c` still passes |

Rules:

1. Implementations of the contract do not live here. They go in `os/<os>/<flavour>/hal/` or `lib/libgmtp/backends/<api>/` (ADR section 4.2).
2. Any change to `gmtp_hal.h` updates ADR section 6, the mock and `tests/unit/hal/test_hal_mock.c` in the same PR. It also bumps the version: while the major number is 0 every contract change bumps the minor number and core and adapter must match exactly; from 1.0 a minor bump only adds, a major bump changes semantics (ADR section 5.6).
3. `gmtp_hal.h` must keep compiling with `-std=c11 -ffreestanding -Wall -Wextra -Werror -pedantic` (also with `-nostdinc` and the stub, and as C++11) and may include only the headers allowed by rule R2 (`tests/ci/check-core-hygiene.sh`). Every function and ops member keeps its context tag (`[any]`, `[atomic]`, `[sleepable]`).
4. Every file starts with `SPDX-License-Identifier: GPL-2.0-only` until Leandro's licence decision on #92 says otherwise.
5. A new `violation()` in the mock comes with a negative test in the same change (`make -C hal mutation` must report 0 survivors).
6. A change to the hygiene script adds or updates a fixture under `tests/ci/fixtures/hygiene/` and its `.expected` file.
