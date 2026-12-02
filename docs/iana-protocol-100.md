# GMTP and IANA IP protocol number 100

Tracking issue: #59 (part of the multi-OS program, #58).

## Decision

GMTP uses **IP protocol number 100**, the value IANA lists for GMTP, as the
default in every tree: the Linux host kernel, the ns-3/DCE library kernel,
the userspace ABI header, the GStreamer plugin, the Python helpers, the
ns-3/DCE applications, the demos, and the tests.

The experimental value **254** (RFC 3692, "Use for experimentation and
testing") that GMTP used from 2014 to 2026 stays available only as an
explicit compatibility option, for ns-3 reproducibility and the thesis
results. RFC 3692 says experimental numbers must not be shipped enabled by
default, so 254 is never the default.

## IANA evidence

Source: <https://www.iana.org/assignments/protocol-numbers/protocol-numbers.xml>
(and the CSV export
<https://www.iana.org/assignments/protocol-numbers/protocol-numbers-1.csv>),
fetched 2 Dec 2026 at 02:29 America/Maceio (05:29 UTC). Registry
`<updated>` date: **2026-03-09**.

Snapshot committed as `docs/iana/protocol-numbers-2026-12-02.xml`
(SHA-256 `87719866f1d7b0afb9acf32b120c3db3fb73289c8f010ea94e14a17502a2c614`).

XML record for 100:

```xml
    <record>
      <value>100</value>
      <name>GMTP</name>
      <description>GMTP</description>
      <xref type="text">[RXB5]</xref>
    </record>
```

CSV row: `100,GMTP,GMTP,,[[RXB5]]` (Decimal, Keyword, Protocol, IPv6
Extension Header, Reference). The IPv6 extension-header column is empty:
GMTP is an upper-layer protocol, not an IPv6 extension header.

XML record for 254, for comparison:

```xml
    <record>
      <value>254</value>
      <description>Use for experimentation and testing</description>
      <ipv6>Y</ipv6>
      <xref type="rfc" data="rfc3692"/>
    </record>
```

## Open point: the `[RXB5]` reference

The reference for 100 is the plain-text tag `[RXB5]`
(`<xref type="text">`). It does not resolve to a person or a document in
the registry's people or reference lists, unlike most entries. It is
therefore not proven by the registry alone that the assignment was made
for this project.

Status: **open, waiting on Leandro**.

- Leandro must confirm that value 100 / keyword GMTP is this project's
  Global Media Transmission Protocol.
- Only with Leandro's explicit approval, in his own words, may anyone ask
  IANA to attach a proper reference (for example the GMTP specification or
  a contact). Nobody has contacted IANA for this change.
- Decision recorded here: _pending_ (update this line with the date and
  Leandro's decision).

## How to select the number

| Component | Default (IANA 100) | Compatibility (254) |
| --- | --- | --- |
| Linux host kernel and ns-3 `liblinux.so` | `CONFIG_GMTP_IPPROTO=100` | `CONFIG_GMTP_IPPROTO_EXPERIMENTAL=y` (sets `CONFIG_GMTP_IPPROTO=254`) |
| Kernel code | uses `GMTP_IPPROTO` (`include/linux/gmtp.h`) | same macro, value 254 |
| Kernel uapi `<linux/in.h>` | `IPPROTO_GMTP = 100` | unchanged; `GMTP_IPPROTO_EXPERIMENTAL` (254) in `<linux/gmtp.h>` uapi |
| `app/include/gmtp.h` (C apps, GStreamer plugin, tests) | `IPPROTO_GMTP` 100 | build with `-DGMTP_IPPROTO_COMPAT_254`, or run with `GMTP_IPPROTO=254` (`gmtp_ipproto()`) |
| ns-3/DCE apps and scenarios (`app/ns-3-dce/gmtp`) | 100 | build with `-DGMTP_IPPROTO_COMPAT_254` (together with a `CONFIG_GMTP_IPPROTO_EXPERIMENTAL=y` liblinux) |
| Python helpers (`app/python/gmtp.py`) | 100 | `GMTP_IPPROTO=254` |
| GStreamer QEMU demo and `verify-demo.py` | 100 | `GMTP_IPPROTO=254` and a 254 kernel |

The kernel option is build-time only. A kernel registers GMTP on exactly one
number; it logs `GMTP: registered on IP protocol 100 (IANA)` (or
`254 (experimental RFC 3692 compatibility)`) at boot.

To reproduce a thesis or ns-3 result recorded with 254: build `liblinux.so`
with `CONFIG_GMTP_IPPROTO_EXPERIMENTAL=y`, and the DCE applications and
scenarios with `-DGMTP_IPPROTO_COMPAT_254`. Packet counts, sizes and timing
do not depend on the protocol number; only the IP header byte differs.

## Wire compatibility between 100 and 254

- 100 and 254 are different IP protocols. A host on 100 does not accept a
  packet with protocol 254 and the reverse is also true. There is no
  translation and no dual registration: mixed deployments do not
  interoperate, and that is intended.
- The relay (GMTP-Inter) netfilter hooks match `GMTP_IPPROTO` only, so a
  relay built for 100 forwards 254 packets as ordinary IP traffic and does
  not act on them (and vice versa). Every node in a GMTP domain must be
  built with the same number.
- `socket(AF_INET, SOCK_GMTP, p)` fails with `EPROTONOSUPPORT` when `p`
  differs from the kernel's number. `p = 0` picks the registered number.
- The GMTP header itself does not carry the IP protocol number, so the
  GMTP payload bytes are identical with 100 and 254.

## Relation to UDP encapsulation (#62)

UDP encapsulation (#62, spec owned by GMTP-CRO) carries the GMTP header
inside UDP and does not use an IP protocol number at all. The UDP
transport is the one meant for hosts that cannot open raw IP sockets
(Windows strategy A, Android, Apple, browsers via gateways). A gateway
that bridges UDP-encapsulated GMTP and native GMTP must emit native packets
with protocol 100. The UDP port and the bridge rule are defined in #62;
this document only fixes the native IP number.

## Checks

- `ci/check-ipproto.sh` fails on a hard-coded 254 outside the files and
  lines that define this option, on `IPPROTO_GMTP` used inside kernel code
  under `gmtp/`, and on a registration patch that does not set 100.
- Raw-IP strategies on other systems use this document for the number:
  Windows raw IP (#77), FreeBSD (#97), Zephyr and lwIP raw sockets.

## Not changed

Historical sources keep 254 on purpose: the 2015/2016 patches under
`patches/`, the archived kernels under `linux/host/old` and
`linux/ns3/old`, the dissertation sources under `docs/master-wendell`, and
the 2014 site.
