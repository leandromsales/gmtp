# GMTP golden vectors

Each `.hex` file is one GMTP packet captured from the Linux kernel GMTP
(host kernel `linux-net-next-latest`, Linux 7.3.0-rc5, x86_64, GCC 14),
taken from the QEMU pcap dumps of the GStreamer-over-GMTP demo of PR #57
(`app/gstreamer/demo/run-qemu-demo.sh`, runs with and without the
GMTP-Inter relay, 1 and 2 clients). Those captures predate #59, so their
IP header carries protocol 254; the GMTP bytes do not depend on the IP
protocol number. `08-data-ipproto100.hex` and
`01-requestnotify-ipproto100.hex` come from the same demo rerun on a kernel
built with #59 (relay on, 2 clients), so their IP header carries protocol
100.

Regenerate or extend with:

```sh
python3 tests/tools/extract-vectors.py tests/vectors run*/segB-router.pcap run*/segA-server.pcap
```

The script keeps the first packet of each type, the GMTP header plus at
most 16 payload bytes, and decodes the fields on its own (Python), so the
`# expect:` line is independent of the C codec under test.

File format:

```
# comment lines (source capture, frame, sizes)
# expect: version=1 type=8 hdrlen=40 ... decoded fields
ip: 4500...     IPv4 header bytes
gmtp: 2100...   GMTP header + up to 16 payload bytes
```

## Covered types

REQUEST (0), REQUESTNOTIFY (1), REGISTER (3), REGISTER_REPLY (4),
ROUTE_NOTIFY (5, with one relay), DATA (8), ACK (9), ELECT_REQUEST (14),
ELECT_RESPONSE (15), CLOSE (16), RESET (17), FEEDBACK (18). The demo does
not send RESPONSE, DATAACK, MEDIADESC, DATAPULL_*, RELAYQUERY_* or
DELEGATE_*; those are covered by the unit tests' round trips only.

## The legacy Linux wire format

The kernel sends `struct gmtp_hdr` (`include/uapi/linux/gmtp.h`) as GCC
lays it out on little-endian x86_64. Measured layout (36 bytes):

| Bytes | Content |
| --- | --- |
| 0 | bits 0-1 `version`, bits 2-6 `type`, bit 7 zero |
| 1 | padding (zero) |
| 2-3 | little-endian 16-bit word: bits 0-10 `hdrlen` (bytes), rest zero |
| 4-5 | little-endian 16-bit word: bits 0-11 `server_rtt`, bit 12 `pull`, bit 13 `relay` |
| 6-7 | `sport`, network order |
| 8-9 | `dport`, network order |
| 10-11 | padding (zero) |
| 12-15 | `seq`, **host (little-endian) order** (`output.c` stores it without `htonl`) |
| 16-19 | `transm_r`, host (little-endian) order |
| 20-35 | `flowname` (16 bytes) |

Variable headers follow at byte 36 with their x86_64 `sizeof()` (the
kernel's `gmtp_packet_hdr_variable_len()`): DATA/ACK 4, DATAACK 8,
FEEDBACK 8, REGISTER 16, REGISTER_REPLY/ROUTE_NOTIFY 2 (+20 per relay),
REQUESTNOTIFY 36, ELECT_REQUEST 17, ELECT_RESPONSE 1, DELEGATE(_REPLY) 24,
RESET 4, others 0.

Findings for the multi-OS work (#60, #62):

1. The wire format is defined by compiler bit-field layout and host byte
   order, not by a specification. `test_kernel_layout bytes` shows that on
   big-endian s390x the same struct differs from the x86_64 wire in 13 of
   36 bytes (bit-field order in bytes 0 and 2-5, and `seq`/`transm_r`).
   A big-endian or non-GCC port must use an explicit codec such as
   `tests/support/gmtp_wire.c`, and the UDP specification (#62) should
   define a byte-exact format.
2. The kernel leaves `version` at 0 in REGISTER_REPLY and ELECT_RESPONSE
   packets (see `04-register-reply.hex`, `15-elect-response.hex`); every
   other type carries version 1. Receivers do not check the version today.
3. The 2016 userspace test `app/tests/gmtp_hdr_test.c` uses packet-type
   numbers (DATA 1, REGISTER_REPLY 7, ROUTE_NOTIFY 8, INVALID 16) that do
   not match the kernel enum (DATA 8, REGISTER_REPLY 4, ROUTE_NOTIFY 5,
   INVALID 21). The new tests take the numbers from the kernel header.

## Alignment with GMTP-over-UDP Profile 1 (PR #125, #62)

`docs/spec/gmtp-over-udp.md` Section 5.2 defines "Profile 1": the 36-octet
fixed header as the kernel emits it (version/type in octet 0, padding in
octets 1 and 10-11, `hdrlen`, `server_rtt`, `seq` and `transm_r`
little-endian, ports big-endian). That is exactly the layout of the captures
above and of `tests/support/gmtp_wire.c`.

`wire.udp_profile1_vectors` (`tests/tools/check-udp-vectors.py`) feeds the
inner packet of every vector in `tests/vectors/gmtp-over-udp/vectors.json`
to `test_vectors` with a synthetic IPv4 header on protocol 100: every field
must decode to the value in the JSON and the packet must rebuild byte for
byte. On the PR #125 tree all 42 inner packets (21 types, 2 variants each)
pass; the 5 shim-only control messages have no inner packet and are
skipped. The test is skipped (exit 77) while `vectors.json` is not on the
branch.

Differences to keep in mind:

- Profile 1 says `version` MUST be 1, but the kernel sends 0 in
  REGISTER_REPLY and ELECT_RESPONSE (finding 2 above: `output.c` builds
  those headers without setting `gh->version`). The captured vectors keep
  the real value. A GMTP-UDP gateway that enforces Section 5.4 would drop
  these two packet types from a native kernel until the kernel is fixed.
- Profile 1 requires receivers to drop packets with non-zero padding. The
  kernel and `gmtp_wire.c` do not check padding today.
- `app/web/src/gmtp-wire.mjs` (PR #122) encodes a 32-octet network-order
  header and does not match Profile 1 or these vectors; it should be
  switched to Profile 1 and tested against `vectors.json`.
