# Fixtures for tests/ci/check-core-hygiene.sh

Run with `make -C hal hygiene-selftest` (or `sh tests/ci/hygiene-selftest.sh`).
These files are test data for the CI guard of ADR-0001 section 9. They are
not part of any build, and most of them break a rule on purpose.

| Root | Purpose | Expected |
| --- | --- | --- |
| `bad/` | one fixture per rule R1 (all sub-rules, including `..` includes and includes that resolve outside the includer's tree), R3, R4, R5, R6, R7, R8 (VLA and missing headers), R9 (symbol names, undefined symbols, writable data) | exit 1, exactly the hits in `bad.expected` |
| `bad-hal/` | a HAL header with a libc include, no SPDX line and a mismatched guard | exit 1, `bad-hal.expected` |
| `bad-m32/` | a 64-bit division that needs `__udivdi3` under `-m32`; run only when the compiler accepts `-m32` (otherwise the self-test prints SKIPPED) | exit 1, `bad-m32.expected` |
| `good/` | false-positive traps: forbidden words in comments and strings, `ops->free()`, `case X:` lines, a transport self-include, a path with a space, a const table of function pointers, the protocol number in `core/include/gmtp/proto.h` | exit 0 |
| (generated) | a root without `hal/include/gmtp_hal.h` | exit 1, `R2-hal-missing` |
| (generated) | a root that does not exist | exit 2 |

The self-test copies the real `hal/include/gmtp_hal.h` into `bad/` and
`good/` before it runs, so the fixtures follow the contract as it changes.
