# Portable GMTP core (`core/`)

The OS-free C11 protocol library of issue #61, behind `hal/include/gmtp_hal.h`
(ADR-0001). GMTP-over-UDP Profile 1 framing lives in `transport/udp/` under
the same hygiene rules.

| Path | Contents |
| --- | --- |
| `include/gmtp/proto.h` | The only definition of the IANA and experimental IP protocol numbers (R7) |
| `include/gmtp/wire.h`, `wire/` | 36-byte Profile 1 header, variable sub-headers, checksums |
| `include/gmtp/fsm.h`, `fsm/` | Client, server and relay connection state machine |
| `include/gmtp/cc.h`, `cc/mcc`, `cc/ucc` | GMTP-MCC (TFRC equation) and GMTP-UCC |
| `include/gmtp/relay.h`, `relay/` | Flow / client tables and reporter election |
| `include/gmtp/hash.h`, `util/` | Flowname and relay-id helpers |
| `include/gmtp/core.h`, `core.c` | Instance (`gmtp_core_create` / `destroy`) and object sizes |

`MEDIADESC`, `DATAPULL_*` and `RELAYQUERY_*` are recognised as type numbers
with no variable sub-header. Their layouts stay undefined until issue #23 is
decided; a default GMTP-UDP endpoint treats types 2, 11, 12 and 13 as
unimplemented (rule P7).

The Linux kernel still builds from `gmtp/` as before. Consuming this core
from `net/gmtp` (no duplicate copy) is issue #71.
