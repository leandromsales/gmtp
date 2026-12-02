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
| `include/gmtp/hash.h`, `util/hash.c` | Flowname and relay-id helpers |
| `include/gmtp/addr.h`, `util/addr.c` | Family-agnostic IPv4/IPv6 addresses, multicast groups, UDP checksums (#63) |
| `include/gmtp/core.h`, `core.c` | Instance (`gmtp_core_create` / `destroy`) and object sizes |

`MEDIADESC`, `DATAPULL_*` and `RELAYQUERY_*` are recognised as type numbers
with no variable sub-header. Their layouts stay undefined until issue #23 is
decided; a default GMTP-UDP endpoint treats types 2, 11, 12 and 13 as
unimplemented (rule P7).

The Linux kernel module (`net/gmtp`) compiles these sources through the
HAL adapter in `os/linux/kernel/` (`-DGMTP_HAL_ENV_LINUX_KERNEL`, issue #71).
`gmtp.sh --apply` symlinks `core/`, `hal/include/gmtp_hal.h` and that
adapter into the host and NUSE trees. The MCC equation used by the kernel
is this copy (`mcc_calc_x()` is a wrapper in `os/linux/kernel/gmtp_core_compat.c`).

## IPv6 (#63)

`struct gmtp_hal_addr` (16 octets plus `scope_id`, ADR-0001 section 11) is
the address type of the core and of GMTP-over-UDP. Relay client keys, UDP
unicast 6-tuples, reporter-channel handles and multicast channel keys all
store a canonical form: an IPv4-mapped IPv6 address (`::ffff:a.b.c.d`)
is converted to IPv4 before comparison, hashing or writing a 4-octet
Profile 1 field, as required by `docs/spec/gmtp-over-udp.md` section 10.1.

Profile 1 still has only 4-octet address fields. An IPv6 address is
signalled with 0.0.0.0 in the field plus an ADDR6 option (section 10.2);
TARGET and ORIGIN already carry an explicit family. IPv4 organization-local
multicast stays in 239.192.0.0/14; IPv6 uses an organization-local
transient group under `ff18::/16` (scope 8, flag T=1; `ff38::/16` is also
recognised). UDP checksums use the IPv4 or IPv6 pseudo-header (RFC 768 /
RFC 8200 section 8.1); a zero UDP checksum is never produced.

**Kernel IPv6 path.** The Linux kernel implementation remains IPv4-only
(`gmtp_v4_rcv`, `AF_INET` protosw). An `AF_INET6` protosw in
`os/linux/kernel` is a follow-up after #71 (the kernel consuming `core/`
from `net/gmtp`). This tree does not claim native GMTP over IPv6 in the
kernel.

**libgmtp end-to-end.** Loopback tests over `::1` and over an IPv6-only
network namespace belong to #64 (the portable userspace library and its
socket backends).
