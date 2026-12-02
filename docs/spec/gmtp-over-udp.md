# GMTP over UDP (GMTP-UDP): wire format and encapsulation

| | |
| --- | --- |
| Status | Draft 1, for GMTP-REV review. Normative once merged. |
| Issue | [#62](https://github.com/leandromsales/gmtp/issues/62) (epic [#58](https://github.com/leandromsales/gmtp/issues/58), milestone M0) |
| Depends on | #60 (shared-core ADR). Implemented by #64 (libgmtp), #65 (relayd and gateway); vectors consumed by #67; IPv6 work in #63; protocol number in #59 |
| Wire source of truth | `linux/patches/host-linux-net-next-latest/include/uapi/linux/gmtp.h` (identical to the ns-3 copy) and the senders in `gmtp/common/net/gmtp/output.c` and `gmtp/common/net/gmtp/gmtp-inter/build.c`, at `origin/main` 1b37d38 |
| Test vectors | `tests/vectors/gmtp-over-udp/` (`vectors.json`, generator `gen_vectors.c`, independent checker `check_vectors.py`, `regen.sh`) |

Sections 4 to 10 and 12 are **normative**. Sections 1 to 3, 11, 13 and 14 are **informative**. Each section heading says which it is.

## Contents

1. Introduction (informative)
2. Conventions and terminology (normative)
3. Overview (informative)
4. GMTP-UDP shim header (normative)
5. Inner Profile 1: the GMTP v1 wire layout (normative)
6. Use of UDP: ports, checksums, demultiplexing, MTU (normative)
7. NAT traversal, keepalive and rebinding (normative)
8. Mapping GMTP functions onto UDP (normative)
9. Interoperation with native GMTP on IP protocol 100 (and 254) (normative)
10. IPv6 (normative)
11. Security considerations (informative, with normative requirements in 7 and 8)
12. Port and service-name plan (normative for implementations; IANA steps need Leandro's approval)
13. Test vectors (informative)
14. Notes for GMTP-CTO and GMTP-REV, open questions (informative)
15. References

---

## 1. Introduction (informative)

GMTP today runs directly on IP with protocol number 254 (`IPPROTO_GMTP` in `app/include/gmtp.h` and `linux/patches/*/registration.diff`); #59 moves it to the IANA-assigned value 100. A native IP protocol needs kernel code (or raw sockets with administrator rights) on every host, and most NATs and firewalls drop protocols other than TCP, UDP and ICMP. The user-space ports of the multi-OS program (Windows, Apple, Android, FreeBSD user space, embedded, Linux user space) therefore need GMTP carried in UDP.

This document specifies that encapsulation, GMTP-UDP. It follows the approach of DCCP-UDP [RFC6773]: the transport header is carried unchanged after a UDP header, the transport ports stay inside, and the UDP checksum protects the datagram. It borrows from QUIC [RFC9000] for address validation and path validation, and from DPLPMTUD [RFC8899] for path MTU. Unlike DCCP-UDP, it adds a small 8-byte shim in front of the GMTP header, because the GMTP v1 header has no checksum, no magic value, and a first byte that collides with STUN [RFC8489] (Section 4.1 explains why).

The GMTP bytes inside the shim are the same bytes that a native GMTP host puts after the IP header. A gateway (Section 9) can therefore move packets between native GMTP and GMTP-UDP without re-encoding them.

## 2. Conventions and terminology (normative)

The key words "MUST", "MUST NOT", "REQUIRED", "SHALL", "SHALL NOT", "SHOULD", "SHOULD NOT", "RECOMMENDED", "NOT RECOMMENDED", "MAY", and "OPTIONAL" in this document are to be interpreted as described in BCP 14 [RFC2119] [RFC8174] when, and only when, they appear in all capitals, as shown here.

- **Native GMTP**: GMTP carried directly in IPv4 with IP protocol 100 (or 254 in compatibility mode, see #59).
- **GMTP-UDP**: GMTP carried in UDP as specified here.
- **Shim**: the GMTP-UDP header defined in Section 4 (8 octets plus options).
- **Inner packet**: the GMTP packet (fixed header, variable part, payload) that follows the shim.
- **Profile**: the byte layout of the inner packet. Profile 1 (Section 5) is the GMTP v1 layout that the Linux kernel implementation emits.
- **Control message**: a shim with the K flag set and no inner packet (keepalive, probe, probe acknowledgement).
- **Endpoint**: a GMTP-UDP client, server, relay (GMTP-Inter), reporter or gateway.
- **UDP 4-tuple**: <source IP, source UDP port, destination IP, destination UDP port>.
- **GMTP-UDP 6-tuple**: the UDP 4-tuple plus the GMTP source and destination ports of the inner header.
- **Wire field byte orders**: "BE" is network byte order (most significant byte first); "LE" is little-endian. All shim fields are BE.

## 3. Overview (informative)

### 3.1 Packet layout

```
+-----------------------------------+
|   IPv4 or IPv6 header             |  20+ / 40+ octets
+-----------------------------------+
|   UDP header [RFC768]             |  8 octets, checksum mandatory (6.3)
+-----------------------------------+
|   GMTP-UDP shim (Section 4)       |  8 octets + options (multiple of 4)
+-----------------------------------+
|   GMTP fixed header (Profile 1)   |  36 octets          \
+-----------------------------------+                      |  byte-identical to the
|   GMTP variable part (by type)    |  0..2011 octets      |  IP payload of a native
+-----------------------------------+                      |  GMTP packet (Section 9)
|   GMTP payload (media)            |  rest of datagram   /
+-----------------------------------+
```

### 3.2 Deployment modes

1. **End to end over UDP.** Client, relays and server all run libgmtp (#64) or relayd (#65).
2. **Mixed.** A gateway (Section 9) joins a native GMTP network (kernel module, ns-3/DCE) to GMTP-UDP endpoints.
3. **Behind NAT.** Clients sit behind NAT and reach a relay or server with a public UDP endpoint (Section 7).

Native GMTP relays are on-path interceptors: they see the client's Request because it is sent with TTL 1 (`hook_func_gmtp_out()` in `gmtp/host/net/gmtp/ipv4.c`) and they hook netfilter. A UDP datagram is not intercepted by routers, so GMTP-UDP makes relay discovery explicit (Section 8.2).

## 4. GMTP-UDP shim header (normative)

### 4.1 Why a shim

The GMTP v1 header (Section 5) has three properties that make "UDP header then GMTP header" (the DCCP-UDP layout) unsafe:

1. It has **no checksum** field. Over native IP, a GMTP packet has no transport-level integrity check at all.
2. Its first octet is `version | type << 2` (Section 5.2). For REQUEST it is `0x01`, which a STUN-aware demultiplexer reads as STUN (first octet 0 to 3, [RFC8489] Section 5 and [RFC9443]).
3. It has **no magic or version** that a receiver can check cheaply before parsing, and no room for UDP-specific data (path token, target address, IPv6 addresses) without changing the v1 layout.

The shim fixes all three without touching the inner bytes.

### 4.2 Format

```
 0                   1                   2                   3
 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|  Magic0 = 0x0E |  Magic1 = 0x47 |  SVer |K|C|0|0|   Shim Len    |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|  Inner Profile |  Reserved = 0 |          Shim Checksum         |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|           Options (TLV), present iff Shim Len > 2              |
|                  padded to a multiple of 4 octets              |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
```

| Octet(s) | Field | Value and rules |
| --- | --- | --- |
| 0 | Magic0 | `0x0E`. Chosen from the range 4 to 15, which the multiplexing scheme of [RFC7983] as updated by [RFC9443] leaves unassigned (STUN 0..3, ZRTP 16..19, DTLS 20..63, TURN channel 64..79, QUIC 80..127 and 192..255, RTP/RTCP 128..191). GMTP-UDP can therefore share a UDP port with STUN and DTLS. |
| 1 | Magic1 | `0x47` (ASCII "G"). |
| 2, bits 7..4 | SVer | Shim version. This document defines **1**. A receiver MUST discard a datagram with any other SVer. |
| 2, bit 3 | K | Control message. K=1: there is no inner packet; Inner Profile MUST be 0; the datagram is processed by Section 7. |
| 2, bit 2 | C | Shim Checksum present (Section 6.3.2). |
| 2, bits 1..0 | reserved | MUST be sent as 0; a receiver MUST discard the datagram if either bit is 1. |
| 3 | Shim Len | Length of the shim including options, in 4-octet words. Minimum 2 (no options), maximum 255 (1020 octets). A receiver MUST discard the datagram if Shim Len < 2 or Shim Len x 4 > UDP payload length. |
| 4 | Inner Profile | `0x00` = none (only with K=1). `0x01` = GMTP v1 legacy layout (Section 5). `0x02`..`0xFF` reserved: a receiver MUST discard a datagram with a profile it does not implement. |
| 5 | Reserved | MUST be sent as 0; a receiver MUST discard the datagram if it is not 0. |
| 6..7 | Shim Checksum | BE. When C=1, the Internet checksum of Section 6.3.2. When C=0, MUST be sent as 0 and MUST be ignored. |
| 8.. | Options | Section 4.3. |

The inner packet starts at octet `Shim Len x 4` and runs to the end of the UDP payload. Its length is `UDP length - 8 - Shim Len x 4`; there is no separate length field, as in [RFC6773].

### 4.3 Options

Options use a type-length-value format. **Type** is one octet. For every type except PAD1, the next octet is **Length**, the total length of the option in octets including Type and Length (so Length >= 2). Bit 7 of Type is the **skip bit**: a receiver that does not understand an option with the skip bit set MUST ignore it; a receiver that does not understand an option with the skip bit clear MUST discard the datagram. Options MAY appear in any order. An option type that is not marked "repeatable" MUST NOT appear more than once; a receiver MUST discard a datagram that repeats one.

| Type | Name | Length | Value | Used in |
| --- | --- | --- | --- | --- |
| 0x00 | PAD1 | (none, 1 octet) | none | anywhere, to reach a 4-octet boundary (repeatable) |
| 0x01 | PADN | 2..255 | Length-2 octets, sent as zero, ignored | anywhere (repeatable) |
| 0x02 | KEEPALIVE | 10 | Kind (1 octet): 0 keepalive, 1 probe, 2 probe-ack; Reserved (1 octet, 0); Nonce (4 octets, BE); Size (2 octets, BE): for probe and probe-ack the probed UDP payload size, else 0 | control messages only (Section 7) |
| 0x03 | PATH_TOKEN | 10 | 8-octet token chosen by the connection initiator (Section 7.4) | upstream packets of a connection, keepalives |
| 0x04 | TARGET | 10 (IPv4) or 22 (IPv6) | Family (1 octet: 4 or 6); Reserved (1 octet, 0); UDP port (2 octets, BE); address (4 or 16 octets, BE) | REQUEST or REGISTER sent to a relay instead of the server (Section 8.2) |
| 0x05 | ADDR6 | 20 | Field id (1 octet, Section 10.2); Index (1 octet); IPv6 address (16 octets) | any packet that names an IPv6 address in an IPv4 field (repeatable) |
| 0x06 | COOKIE | 10 | 8-octet address-validation cookie (Section 7.3) | first replies to a new peer, and the peer's echo |
| 0x84 | ORIGIN | 8 (IPv4) or 20 (IPv6) | Family (1 octet: 4 or 6); IP protocol (1 octet: 100, 254, or 17 for UDP); original source address | set by a gateway (Section 9); informational, skip bit set |

The options area MUST be padded with PAD1 or PADN so that the shim is a multiple of 4 octets. All other type values are reserved for future versions of this document.

### 4.4 Receive processing

A receiver processes a UDP datagram that arrives on a GMTP-UDP socket in this order. Any failed check discards the datagram silently (a counter SHOULD be incremented; the receiver MUST NOT send a RESET or any other reply for a datagram that fails these checks).

1. UDP checksum (Section 6.3.1).
2. UDP payload length >= 8, Magic0 = 0x0E, Magic1 = 0x47. If Magic0 is in 0..3 or 20..63 and the endpoint also runs STUN or DTLS on the port, hand the datagram to that protocol instead.
3. SVer = 1, reserved bits and octet 5 are 0, Shim Len is valid (Section 4.2).
4. If C=1, verify the Shim Checksum.
5. Parse the options; apply the skip-bit rule; check the lengths of known options.
6. If K=1: Inner Profile MUST be 0; process as a control message (Section 7). Any octets after the shim are a probe body: they MUST be ignored.
7. If K=0: Inner Profile MUST be implemented; validate the inner packet with the rules of the profile (Section 5.4); demultiplex (Section 6.4).

## 5. Inner Profile 1: the GMTP v1 wire layout (normative)

### 5.1 Scope and origin

Profile 1 is the exact byte image that the existing GMTP implementation (Linux host kernel and ns-3/DCE library) emits. It is fixed by the C structs in `include/uapi/linux/gmtp.h` together with the way the senders assign them. This section turns that into an explicit byte table, so that a portable codec (#61) can produce the same bytes on any compiler and any CPU without using C bit-fields.

Three facts about the real layout matter and differ from the ASCII diagram in the uapi header:

1. **The fixed header is 36 octets, not 32.** The struct mixes `__u8` and `__be16` bit-fields; GCC does not let a bit-field cross the boundary of its declared type, so `hdrlen` starts at octet 2 and `server_rtt` at octet 4, and alignment inserts padding at octets 1 and 10..11. The kernel already says so: `GMTP_FIXED_HDR_LEN 36 /* theoretically: 32 bytes, In fact: 36 bytes */` (`gmtp/host/net/gmtp/gmtp.h`).
2. **Mixed byte order.** Ports and IPv4 addresses are stored in network order (they come from `inet_sport`, `iph->saddr`, `htonl()`), but `seq`, `transm_r`, `tstamp`, `orig_tstamp`, `hdrlen` and `server_rtt` are assigned in host order (`gh->seq = gcb->seq`, `gh->transm_r = (__be32) gp->tx_media_rate` in `output.c`). On every platform GMTP has run on so far (x86-64 and the ns-3/DCE x86-64 build) host order is little-endian, so these fields are **little-endian on the wire**.
3. **No checksum and no version check.** The header has no checksum field, and `gmtp_check_packet()` (`gmtp/common/net/gmtp/input.c`) does not check `version`.

The layout was verified by compiling the real uapi header (GCC 14.2, x86-64) and writing each field alone (`tests/vectors/gmtp-over-udp/gen_vectors.c` has `_Static_assert`s on every struct size). Profile 1 is **defined** as that little-endian image. An implementation on a big-endian CPU MUST encode Profile 1 with explicit byte operations, not with the structs.

### 5.2 Fixed header (36 octets)

```
 0                   1                   2                   3
 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|0|   Type  |Ver|    padding    |   hdrlen (11 bits, LE, in 16) |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
| server_rtt (12 bits, LE, in 16)  + P, R in octet 5 | sport (BE)|
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|   sport (cont.)   |          dport (BE)        | padding (2)   |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                       seq (32 bits, LE)                        |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                    transm_r (32 bits, LE)                      |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                 flowname (16 octets, opaque)                   |
|                              ...                               |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
```

The diagram is approximate (bit-fields do not draw well); the table is authoritative. "bit 0" is the least significant bit of the octet.

| Octet | Bits | Field | Encoding |
| --- | --- | --- | --- |
| 0 | 1..0 | version | MUST be 1 (`GMTP_VERSION`). |
| 0 | 6..2 | type | packet type, Section 5.3; 0..20 valid. |
| 0 | 7 | padding | MUST be 0. |
| 1 | all | padding | MUST be 0. |
| 2..3 | 10..0 of the LE 16-bit word | hdrlen | total GMTP header length in octets (fixed + variable + relay list), 36..2047. Bits 15..11 of the word MUST be 0. |
| 4..5 | 11..0 of the LE 16-bit word | server_rtt | server RTT in ms, saturated at 4095 (`TO_U12`). |
| 5 | 4 | P (pull) | |
| 5 | 5 | R (relay) | set by a relay on packets it builds. |
| 5 | 7..6 | padding | MUST be 0. |
| 6..7 | | sport | GMTP source port, BE. |
| 8..9 | | dport | GMTP destination port, BE. |
| 10..11 | | padding | MUST be 0. |
| 12..15 | | seq | sequence number, LE (low 32 bits of the 64-bit counters `gss`/`gsr`). |
| 16..19 | | transm_r | transmission rate in bytes/s, LE. |
| 20..35 | | flowname | 16 opaque octets (`GMTP_FLOWNAME_LEN`). |

Senders MUST set every padding bit to 0. Receivers MUST discard a packet whose padding bits are not 0 (this keeps the padding available for a later profile and catches decoders that disagree on the layout).

### 5.3 Packet types and variable parts

The variable part starts at octet 36. Its length for each type is `gmtp_packet_hdr_variable_len()` in the uapi header; the relay list of REGISTER_REPLY and ROUTE_NOTIFY follows it. The payload starts at octet `hdrlen`.

| Type | Name | Variable part (octets) | Emitted by the kernel today |
| --- | --- | --- | --- |
| 0 | REQUEST | 0 | yes |
| 1 | REQUESTNOTIFY | 36 | yes (relay) |
| 2 | RESPONSE | 0 | no (name only) |
| 3 | REGISTER | 16 | yes |
| 4 | REGISTER_REPLY | 2 + 20 x nrelays | yes |
| 5 | ROUTE_NOTIFY | 2 + 20 x nrelays | yes |
| 6 | RELAYQUERY | 0 | no; given a meaning in Section 8.2.2 |
| 7 | RELAYQUERY_REPLY | 0 (+ 20-octet payload, Section 8.2.2) | no; given a meaning in Section 8.2.2 |
| 8 | DATA | 4 | yes |
| 9 | ACK | 4 | yes |
| 10 | DATAACK | 8 | yes |
| 11 | MEDIADESC | 0 | no (name only) |
| 12 | DATAPULL_REQUEST | 0 | no (name only) |
| 13 | DATAPULL_RESPONSE | 0 | no (name only) |
| 14 | ELECT_REQUEST | 17 | yes |
| 15 | ELECT_RESPONSE | 1 | yes |
| 16 | CLOSE | 0 | yes |
| 17 | RESET | 4 | yes |
| 18 | FEEDBACK | 8 | yes |
| 19 | DELEGATE | 24 | yes |
| 20 | DELEGATE_REPLY | 24 | yes |

Offsets below are relative to the start of the variable part (octet 36 of the packet).

**DATA (8)**: 0..3 `tstamp` (LE, ms, `jiffies_to_msecs`).

**ACK (9)**: 0..3 `orig_tstamp` (LE).

**DATAACK (10)**: 0..3 `tstamp` (LE); 4..7 `orig_tstamp` (LE).

**FEEDBACK (18)**: 0..3 `orig_tstamp` (LE); 4 `nclients`; 5..7 padding (0).

**RESET (17)**: 0 `reset_code` (`enum gmtp_reset_codes`, 0..9); 1..3 `reset_data` (for `GMTP_RESET_CODE_PACKET_ERROR`, octet 1 is the type of the offending packet).

**REGISTER (3)**: 0..15 `relay_id` (opaque; the kernel uses MD5 over interface MAC addresses, `gmtp_build_relay_id()`; a self-promoted client uses its IPv4 address, its GMTP port and zeros, `gmtp_v4_promote_request()`).

**REGISTER_REPLY (4), ROUTE_NOTIFY (5)**: 0 bits 1..0 `ucc_type` (`GMTP_DELAY_UCC` 0, `GMTP_MEDIA_ADAPT_UCC` 1), bits 7..2 padding (0); 1 `nrelays` (0..69, `GMTP_MAX_RELAY_NUM`); then `nrelays` relay entries of 20 octets: 0..15 `relay_id`, 16..19 `relay_ip` (IPv4, BE).

**REQUESTNOTIFY (1)**: 0 bits 1..0 `rn_code` (0 OK, 1 WAIT, 2 ERROR), bits 7..2 padding; 1..3 padding; 4..7 `mcst_addr` (IPv4, BE); 8..9 `mcst_port` (BE); 10..25 `relay_id`; 26..27 padding; 28..31 `reporter_addr` (IPv4, BE); 32..33 `reporter_port` (BE); 34 `max_nclients`; 35 padding.

**ELECT_REQUEST (14)**: 0..15 `relay_id`; 16 `max_nclients`.

**ELECT_RESPONSE (15)**: 0 bits 1..0 `elect_code` (0 ACCEPT, 1 REJECT, 2 AUTO), bits 7..2 padding.

**DELEGATE (19), DELEGATE_REPLY (20)**: 0..15 `relay_id`; 16..19 `relay_ip` (IPv4, BE); 20..21 `relay_port` (BE); 22..23 padding.

Padding octets inside variable parts MUST be sent as 0 and SHOULD be ignored on receipt (the kernel zeroes them with `gmtp_zeroed_hdr()`; ignoring keeps interoperability with older senders that copy a received header, as `gmtp_inter_make_route_hdr()` does).

### 5.4 Validation of an inner packet

A GMTP-UDP receiver MUST apply these checks before any other processing. They are the checks of `gmtp_check_packet()` plus the version and padding checks that the kernel omits.

1. Inner length >= 36.
2. version = 1; type <= 20 (`GMTP_PKT_INVALID` is 21); padding bits of octets 0, 1, 3, 5, 10 and 11 are 0.
3. `36 + variable_len(type) <= hdrlen <= inner length`.
4. For REGISTER_REPLY and ROUTE_NOTIFY: `nrelays <= 69` and `hdrlen >= 38 + 20 x nrelays`.
5. Types that the endpoint does not implement (2, 11, 12, 13 in today's code) MUST be discarded without a reply.

### 5.5 Future profile (informative)

A later profile (value 2) is expected to use network byte order for every field, no padding, and a checksum, as a GMTP v2 wire format. It is out of scope here; the shim already lets both profiles share a port. See Section 14.

## 6. Use of UDP (normative)

### 6.1 One GMTP connection per UDP flow

A GMTP-UDP client SHOULD use a distinct local UDP port for each GMTP connection, so that different GMTP connections have different UDP 4-tuples, as [RFC6773] Section 3.8 requires for DCCP-UDP. A shared daemon (relayd, a system service) MAY multiplex many GMTP connections over one UDP port; it then relies on the second demultiplexing stage (Section 6.4).

### 6.2 Ports

- A GMTP-UDP **server, relay or gateway** listens on a configured UDP port and advertises it out of band: configuration, a `gmtp+udp://host:port/flowname` URI, or a DNS SRV record (Section 8.2.3). Until IANA assigns a port (Section 12), implementations MUST NOT hard-code a default listening port in released software.
- For tests and CI only, implementations use the **lab port 61230**. It lies in the Dynamic Ports range 49152-65535 [RFC6335], which RFC 6335 Section 8.1.2 says "MUST NOT be used as a service identifier"; that is why it is a lab constant and not a default. It is outside the default Linux ephemeral range (32768-60999, `ip_local_port_range` [LINUX-SYSCTL]) but inside the Windows dynamic range (49152-65535 [MS-PORTS]), so a Windows CI runner can occasionally find it in use; tests SHOULD fall back to an ephemeral port and pass it to the peer.
- A **client** uses an ephemeral local port.
- The GMTP `sport` and `dport` inside the inner header keep their native meaning (they identify the GMTP connection and, for a server, the media service). They are independent of the UDP ports, as the DCCP ports are in DCCP-UDP.

### 6.3 Checksums

#### 6.3.1 UDP checksum

A sender MUST compute the UDP checksum [RFC768] over IPv4 and over IPv6, and MUST NOT send a zero UDP checksum. A receiver MUST discard a GMTP-UDP datagram whose UDP checksum is zero (IPv4) or wrong. This is the rule of DCCP-UDP ([RFC6773] Section 3.3). The zero-checksum mode that [RFC6935] and [RFC6936] allow for some IPv6 tunnels MUST NOT be used: GMTP v1 has no inner checksum, so the UDP checksum is the only integrity check on the path.

#### 6.3.2 Shim Checksum (optional, end to end)

The UDP checksum is recomputed (or incrementally updated) by every NAT, relay and gateway, so it does not prove that the GMTP bytes are the ones the origin sent. The optional Shim Checksum covers the shim and the inner packet end to end, and does not cover IP addresses or UDP ports, so NATs do not change it.

- When C=1, the Shim Checksum is the 16-bit one's complement of the one's complement sum [RFC1071] of the whole UDP payload (shim with the checksum field set to 0, options, inner packet), padded with one zero octet if its length is odd. If the result is 0x0000 it is sent as 0xFFFF.
- A sender SHOULD set C=1 on every packet that is not DATA or DATAACK, and on every control message. A sender MAY set C=1 on DATA and DATAACK.
- A relay or gateway that forwards an inner packet unchanged SHOULD keep the C flag of the packet it received and MUST recompute the Shim Checksum if it changed the shim (for example by adding ORIGIN). If it changes the inner packet (for example rewriting an address in Section 9.3), it MUST recompute it, which means the checksum then only covers the path from that relay on.

#### 6.3.3 Inner GMTP checksum

GMTP v1 has no checksum field (Section 5.1). Profile 1 does not add one. Native GMTP over IP protocol 100 therefore has no transport-layer integrity check; see Section 14, note N2.

### 6.4 Demultiplexing

1. **Stage 1, UDP.** The datagram arrives on a UDP socket selected by the operating system from the UDP 4-tuple.
2. **Stage 2, shim.** Section 4.4: magic, version, profile, options. STUN and DTLS on the same port are separated here by the first octet.
3. **Stage 3, GMTP connection.** A unicast inner packet is matched to a connection by the GMTP-UDP 6-tuple <remote IP, remote UDP port, remote GMTP port (`sport`), local IP, local UDP port, local GMTP port (`dport`)>. This is the DCCP-UDP rule ([RFC6773] Section 3.8): two clients behind different NAPTs can pick the same GMTP port, so the UDP ports MUST be part of the key. Packets on a multicast channel (Section 8.4) are matched by `flowname`, as the kernel does for `PACKET_MULTICAST` in `gmtp_v4_rcv()`.
4. **No match.** A REQUEST, REGISTER or RELAYQUERY that matches no connection starts the corresponding procedure of Section 8, subject to the address-validation rules of Section 7.3. Any other unmatched packet MUST be discarded; an endpoint MAY answer with RESET (`GMTP_RESET_CODE_NO_CONNECTION`) only to an address it has already validated.
5. **Rebinding.** A packet that matches a connection on everything except the remote IP or remote UDP port is handled by Section 7.4.

### 6.5 MTU, fragmentation and PMTU

- **No fragmentation.** Over IPv4 a sender MUST set the DF bit on GMTP-UDP datagrams (for example `IP_PMTUDISC_PROBE` or `IP_PMTUDISC_DO` on Linux, `IP_DONTFRAGMENT` on Windows). Over IPv6 a sender MUST NOT use the Fragment header for GMTP-UDP. A receiver MAY accept datagrams that the network reassembled.
- **Packetization-layer PMTU.** A sender MUST use DPLPMTUD [RFC8899] with the KEEPALIVE probe and probe-ack of Section 7.2, and MAY also use PTB messages ([RFC1191] for IPv4, [RFC8201] for IPv6) validated as in [RFC8899] Section 4.6.1. In this document PLPMTU is the UDP payload size (shim + inner packet).
- **Base size.** BASE_PLPMTU is 1200 octets of UDP payload, the value [RFC8899] Section 5.1.2 recommends and the minimum QUIC requires ([RFC9000] Section 14). Before the path is validated a sender MUST NOT send a GMTP-UDP datagram larger than 1200 octets of UDP payload. An endpoint MUST NOT use GMTP-UDP on a path that cannot carry 1200 octets (IPv6 guarantees it: 1280 - 40 - 8 = 1232).
- **Maximum media payload.** The usable media payload of a DATA packet is `PLPMTU - Shim Len x 4 - 40` (36-octet fixed header plus the 4-octet DATA part). With no shim options this is:

| Path | IPv4 (MTU 1500) | IPv6 (MTU 1500) | Base, before PLPMTUD |
| --- | --- | --- | --- |
| UDP payload (PLPMTU) | 1472 | 1452 | 1200 |
| Media payload of DATA | 1424 | 1404 | 1152 |
| Native GMTP, for comparison (`gmtp_sync_mss()`: PMTU - IP - 36) | 1444 (DATA part not subtracted, see N5) | n/a (IPv4 only today) | |

- **Relay lists.** A REGISTER_REPLY or ROUTE_NOTIFY that carries `nrelays` entries needs `8 + 38 + 20 x nrelays` octets of UDP payload. At the base size, at most 57 entries fit; at 1472 octets, the protocol limit of 69 (`GMTP_MAX_RELAY_NUM`) fits. A relay that would exceed the current PLPMTU MUST NOT add itself to the list and MUST log it.
- **Socket option.** `GMTP_SOCKOPT_GET_CUR_MSS` in libgmtp returns the current maximum media payload of a DATA packet.

### 6.6 Congestion control

GMTP-UDP carries the GMTP congestion control unchanged: GMTP-MCC (TFRC-based, [RFC5348]-style, see `gmtp/common/net/gmtp/mcc/`) towards reporters and GMTP-UCC at relays. This satisfies the congestion-control requirement of the UDP usage guidelines ([RFC8085] Section 3.1). Control messages (Section 7) are not congestion controlled and MUST be rate limited as stated there.

## 7. NAT traversal, keepalive and rebinding (normative)

### 7.1 Who opens the NAT

GMTP-UDP assumes the common case where the client (and possibly a relay) is behind a NAT and the server or the relay it talks to has a reachable UDP endpoint. The client's first REQUEST (or a relay's REGISTER) creates the NAT mapping. Every later packet to the client MUST be sent from the UDP endpoint that received the REQUEST to the source UDP endpoint of the REQUEST as seen by the receiver. An endpoint behind a NAT that must accept connections (a server or relay in a home network) needs a port mapping configured out of band (manual, PCP, UPnP); this document does not define hole punching.

### 7.2 Keepalives and probes

NAT UDP mappings expire after two minutes or more on compliant NATs ([RFC4787] REQ-5), and often sooner in practice ([RFC8085] Section 3.5). In GMTP the upstream direction can be silent for a long time: an ordinary client that is not a reporter sends no ACK or FEEDBACK while it receives DATA.

- An endpoint that has sent nothing on a UDP 4-tuple for `KEEPALIVE_INTERVAL` while it expects to keep receiving on it MUST send a control message with a KEEPALIVE option, Kind 0. `KEEPALIVE_INTERVAL` defaults to 25 s, MUST be configurable, and MUST NOT be less than 15 s ([RFC8085] Section 3.5). The sender SHOULD add random jitter of plus or minus 20 % to each interval.
- A Kind 0 keepalive does not get an answer.
- A **probe** is Kind 1. It is used for DPLPMTUD (Section 6.5) and for path validation (Section 7.4). Its Size field is the total UDP payload size of the probe; the sender pads the datagram to that size with a zero probe body after the shim. The receiver answers with a **probe-ack**, Kind 2, with the same Nonce and Size, and no probe body. A probe-ack MUST NOT be larger than the probe it answers.
- An endpoint MUST NOT send more than one probe-ack per received probe, and SHOULD limit control messages to a peer to 10 per second.
- An endpoint MUST NOT send any control message to an address that it has not validated (Section 7.3), except a probe-ack whose size is not larger than the probe.
- A connection with no datagram received for `IDLE_TIMEOUT` (default 3 x `KEEPALIVE_INTERVAL`) is closed silently.

### 7.3 Address validation and anti-amplification

A REQUEST is 36 octets; it can start a media stream of megabits per second. With a spoofed source address it would turn a relay or server into a reflector. GMTP-UDP therefore uses the rule of QUIC ([RFC9000] Section 8.1):

- An endpoint that receives a REQUEST, REGISTER or RELAYQUERY from a UDP endpoint it has not validated MUST NOT send to that endpoint more than three times the number of octets it has received from it, until the address is validated.
- To validate it, the endpoint includes a COOKIE option in its first reply (REQUESTNOTIFY, REGISTER_REPLY, RELAYQUERY_REPLY or a Kind 1 probe). The cookie MUST be unpredictable to an off-path attacker (for example an HMAC of the peer's UDP 4-tuple and a time slot under a local secret, [RFC4086] for the randomness).
- The initiator MUST echo the COOKIE option unchanged in its next datagram to that endpoint (an ACK, a keepalive, or any other packet). The address is validated when a datagram with a correct cookie arrives from it.
- DATA MUST NOT be sent to an unvalidated address beyond the three-times budget.

### 7.4 Rebinding and path token

A NAT can change the client's public address or port during a connection (NAT rebinding). The GMTP v1 header carries no connection identifier other than the ports and the flowname, which an attacker can see or guess, so GMTP-UDP adds an optional path token.

- A connection initiator (client, or a relay registering upstream) SHOULD choose a random 8-octet PATH_TOKEN when it opens the connection and include the PATH_TOKEN option in **every** datagram it sends on that connection (REQUEST or REGISTER, ACK, FEEDBACK, DATAACK, keepalives). Downstream packets (DATA from server or relay) do not carry it.
- The responder stores the token with the connection.
- When a datagram matches a connection on everything except the remote IP address or UDP port: if the connection has a token and the datagram carries the same token, the responder MUST validate the new path with a Kind 1 probe carrying a fresh nonce and a COOKIE, and MUST switch the connection to the new UDP endpoint only after it receives the matching probe-ack and cookie from that endpoint ([RFC9000] Section 8.2 path validation). Until then it keeps sending to the old endpoint, within the limits of Section 7.3 for the new one. If the connection has no token, or the token differs, the datagram MUST be treated as unmatched (Section 6.4, item 4).
- The token is not a security credential against an on-path attacker; Section 11.

## 8. Mapping GMTP functions onto UDP (normative)

### 8.1 Connection setup and teardown

The GMTP state machine is unchanged. REQUEST, REGISTER, REGISTER_REPLY, REQUESTNOTIFY, ROUTE_NOTIFY, DATA, ACK, FEEDBACK, ELECT_*, DELEGATE*, CLOSE and RESET are carried as Profile 1 inner packets with the same field semantics as in native GMTP. Retransmission timers, sequence numbers (`iss`, `gss`, `gsr`) and rate fields are unchanged.

Where native GMTP reads an address from the IP header, GMTP-UDP reads the remote UDP endpoint instead:

| Native source of the value | GMTP-UDP replacement |
| --- | --- |
| `iph->saddr` of the received packet (for example `relay_ip = ip_hdr(rcv_skb)->saddr` in `gmtp_make_delegate()`, the self-promoted `relay_id` in `gmtp_v4_promote_request()`) | remote IP address of the UDP datagram (after NAT) |
| `gh->sport` used as the relay's port in DELEGATE (`relay_port = rxgh->sport`) | unchanged (GMTP port); the relay's UDP port is the source UDP port of the datagram, or the port in TARGET |
| destination IP of a REQUEST (the server) | the TARGET option, if the REQUEST went to a relay (8.2.1); otherwise the destination of the datagram |

### 8.2 Relay discovery

Native discovery relies on a first-hop relay intercepting a REQUEST sent with TTL 1; when the Request is retransmitted a fourth time the client promotes itself to relay and sends REGISTER to the server (`hook_func_gmtp_out()` and `gmtp_v4_promote_request()` in `gmtp/host/net/gmtp/ipv4.c`). Routers do not intercept UDP, so GMTP-UDP uses the following methods, in this order of preference. An implementation MUST support 8.2.1 and 8.2.4, and MAY support 8.2.2 and 8.2.3.

#### 8.2.1 Configured relay (REQUIRED)

The client is configured with a relay's UDP endpoint. It sends its REQUEST to that endpoint with a TARGET option that names the server's UDP endpoint, and `dport` set to the server's GMTP port, exactly as in a native REQUEST. The relay processes it as `gmtp_inter_request_rcv()` does for an intercepted REQUEST: it answers the client with REQUESTNOTIFY and, if it does not yet carry the flow, sends REGISTER to the server's UDP endpoint from TARGET (or to its own upstream relay, relay to relay, with its own TARGET). A relay MUST NOT forward to a TARGET that its policy does not allow (open-relay abuse, Section 11).

#### 8.2.2 Local discovery with RELAYQUERY (OPTIONAL)

Packet types 6 and 7 exist in the type enum but are never sent by the current code. GMTP-UDP gives them this meaning:

- A client sends RELAYQUERY (type 6, header only, `flowname` set to the wanted flow, `dport` the server's GMTP port) to the discovery group on the lab or configured port: IPv4 `239.255.71.77` (IPv4 Local Scope 239.255.0.0/16, [RFC2365] Section 6.1) with TTL 1, or IPv6 link-local scope `ff02::` group configured by the deployment ([RFC4291] Section 2.7). These group addresses are deployment-local; this document does not ask IANA for a group.
- A relay that accepts clients for that flow answers by unicast with RELAYQUERY_REPLY (type 7, header only, `hdrlen` 36) whose **payload** is one 20-octet relay entry (`relay_id`, `relay_ip`); if the relay's address is IPv6, `relay_ip` is 0 and an ADDR6 option with field id 5 carries it. The relay's UDP port is the source port of the reply.
- The client then proceeds as in 8.2.1 with the relay that answered first.

#### 8.2.3 DNS SRV (OPTIONAL, after service-name registration)

A deployment MAY publish `_gmtp._udp.<domain>` SRV records [RFC2782] for relays and servers. The service name "gmtp" is not registered yet (checked in the IANA registry on 2 Dec 2026); Section 12 gives the plan. Until then this method MUST NOT be enabled by default.

#### 8.2.4 Direct to server and self-promotion (REQUIRED)

With no relay configured or found, the client sends REQUEST to the server's UDP endpoint. If three retransmissions of the REQUEST get no REQUESTNOTIFY, it promotes itself to relay on the next attempt and sends REGISTER directly to the server, as native GMTP does. In GMTP-UDP the promoted client MUST use a random 16-octet `relay_id` (not its IP address and port, which collide across NATs: many clients are 192.168.x.y behind different NATs).

### 8.3 Relay to relay and route notification

A relay that registers upstream is a GMTP-UDP initiator towards the next relay or the server, with its own UDP socket, PATH_TOKEN and TARGET. REGISTER_REPLY and ROUTE_NOTIFY carry the relay list unchanged; a relay that appends itself uses its own reachable address in `relay_ip` (or 0 plus ADDR6 field id 4 with Index equal to its position in the list). REPORTER election (ELECT_REQUEST/RESPONSE), DELEGATE and DELEGATE_REPLY are unicast between the endpoints exactly as native.

### 8.4 Media delivery: unicast tree and optional UDP multicast

Native relays put each flow on an IPv4 multicast channel taken from 239.192.0.0/14 (`get_mcst_v4_addr()` in `gmtp/common/net/gmtp/gmtp-inter/gmtp-inter.c`, Organization Local Scope, [RFC2365] Section 6.2) and announce it in REQUESTNOTIFY (`mcst_addr`, `mcst_port`).

- **Default: unicast tree.** A GMTP-UDP relay sends a copy of each DATA packet to each client's UDP endpoint. It announces this with `mcst_addr` = 0.0.0.0 and `mcst_port` = 0 in REQUESTNOTIFY. The client then receives DATA on the socket that sent the REQUEST. Relays chain the same way (a relay is a client of its upstream relay). This works through NAT and needs no multicast routing.
- **Optional: UDP multicast.** Inside an administrative domain that routes multicast, a relay MAY announce a channel: IPv4 from 239.192.0.0/14 as today, or IPv6 with organization-local scope (`ff08::/16`, [RFC4291] Section 2.7) carried in ADDR6 field id 2. In GMTP-UDP, `mcst_port` is the **UDP** destination port of the channel; the relay chooses it (it MUST be at least 1024 and need not equal the server's GMTP port) and also writes it into the `dport` of the DATA packets it sends to the channel. Clients join the group (IGMP/MLD) and bind that UDP port with address reuse enabled. Clients that cannot join MUST fall back to unicast by sending a new REQUEST; the relay then answers with `mcst_addr` 0.
- Reporters (FEEDBACK) and ACKs always go by unicast to the relay's UDP endpoint.

### 8.5 CLOSE and RESET

CLOSE and RESET are carried unchanged. A RESET sent to a GMTP-UDP peer MUST go to a validated address (Section 7.3). After CLOSE, an endpoint SHOULD keep the GMTP-UDP 6-tuple for `GMTP_TIMEWAIT_LEN` (60 s in `gmtp.h`) to absorb late packets, and MUST then forget the path token and cookie state.

## 9. Interoperation with native GMTP on IP protocol 100 (and 254) (normative)

This section is what the gateway mode of relayd (#65) implements.

### 9.1 Model

A gateway has a native side (raw IP protocol 100 socket or the kernel module) and a GMTP-UDP side. It is a GMTP relay for both sides: it terminates the flows it is a relay for, or forwards packets unchanged where Section 9.3 allows. It keeps a translation table with one entry per GMTP connection:

`{native peer IPv4, GMTP sport, GMTP dport, flowname}  <->  {UDP peer endpoint, path token, cookie state}`

### 9.2 Native to UDP

1. Validate the native packet with Section 5.4.
2. Take the IP payload as the inner packet **unchanged** (Profile 1 is byte-identical to it).
3. Rewrite the address fields listed in 9.3 if needed.
4. Build the shim: K=0, Inner Profile 1, ORIGIN option (family 4, protocol 100 or 254, native source address), C=1 (the native packet had no checksum; the Shim Checksum gives the UDP side end-to-end integrity from the gateway on).
5. Send to the UDP peer endpoint of the table entry, with the UDP checksum.

### 9.3 Address fields that cross realms

Profile 1 embeds IPv4 addresses in REQUESTNOTIFY (`mcst_addr`, `reporter_addr`), DELEGATE and DELEGATE_REPLY (`relay_ip`, `relay_port`), and the relay lists of REGISTER_REPLY and ROUTE_NOTIFY. An address from one side is often unreachable from the other (private addresses, NAT, IPv6-only UDP clients). When a gateway forwards such a packet and the address is not reachable from the destination side, it MUST replace the address (and port, for DELEGATE) by its own endpoint on the destination side and create the table entry that relays the traffic, like an application-level gateway. For a multicast channel that UDP clients cannot join, the gateway joins the native channel itself and rewrites REQUESTNOTIFY to `mcst_addr` 0.0.0.0, `mcst_port` 0 (unicast tree, Section 8.4). A gateway that rewrites a packet MUST recompute the Shim Checksum.

### 9.4 UDP to native

1. Validate the shim and the inner packet (Section 4.4, 5.4). Control messages (K=1) are handled locally and never forwarded to the native side.
2. Strip the UDP header and the shim; drop the options after using them (TARGET selects the native server, PATH_TOKEN and COOKIE stay in the table, ADDR6 is applied by rewriting per 9.3).
3. Send the inner packet as an IPv4 packet with protocol 100 (or 254 when configured, see 9.5) **from the gateway's own address**. The gateway MUST NOT use the ORIGIN address or the UDP peer's address as the IP source (that would be spoofing). TTL 64, as `gmtp_inter_build_register()` uses.
4. A REQUEST from a UDP client towards a native server is sent by the gateway as a native REQUEST from the gateway (the gateway acts as the client's relay); the native TTL-1 interception is not used across a gateway.

### 9.5 Protocol 100 and 254

Native GMTP on protocol 254 and on protocol 100 use the same Profile 1 bytes; they differ only in the IP protocol number, and a native host on one does not receive the other (#59). A gateway MAY bridge 254 and 100 when configured to (for the ns-3 and thesis reproducibility setups); it MUST NOT do so by default, because protocol 254 is for experimentation and testing only and must not be enabled by default in products ([RFC3692] Section 1). On the GMTP-UDP side the protocol number does not exist; the ORIGIN option records it for diagnostics.

## 10. IPv6 (normative)

### 10.1 Transport

GMTP-UDP runs over IPv6 exactly as over IPv4, with the IPv6 rules of Sections 6.3.1 (UDP checksum mandatory, [RFC8200] Section 8.1), 6.5 (no fragmentation, PMTU [RFC8201], base 1200) and 8.4 (MLD for multicast). Implementations SHOULD use dual-stack sockets and MUST store remote addresses in a 16-octet form in connection keys (#63). An IPv4-mapped IPv6 address (`::ffff:a.b.c.d`) from a dual-stack socket MUST be converted to IPv4 before it is written into an IPv4 field or compared with one.

### 10.2 IPv6 addresses in Profile 1 fields

Profile 1 has only 4-octet address fields. When the address to write is IPv6, the sender writes 0.0.0.0 in the field and adds an ADDR6 option (Section 4.3) with:

| Field id | Field | Index |
| --- | --- | --- |
| 1 | DELEGATE / DELEGATE_REPLY `relay_ip` | 0 |
| 2 | REQUESTNOTIFY `mcst_addr` | 0 |
| 3 | REQUESTNOTIFY `reporter_addr` | 0 |
| 4 | REGISTER_REPLY / ROUTE_NOTIFY relay list `relay_ip` | position in the list, 0-based |
| 5 | RELAYQUERY_REPLY payload `relay_ip` | 0 |

ADDR6 has the skip bit clear: an endpoint that does not implement IPv6 MUST discard a packet that carries it, rather than use 0.0.0.0. A gateway towards native GMTP (IPv4 only today) applies Section 9.3 and substitutes its own IPv4 address.

## 11. Security considerations (informative)

GMTP v1 has no authentication or encryption, natively or over UDP. GMTP-UDP does not change that; it limits what UDP adds.

- **Reflection and amplification.** A spoofed REQUEST could make a relay or server stream media to a victim. Section 7.3 (three-times limit and COOKIE validation) makes this a bounded reflection, as in QUIC. Control messages never grow (probe-ack <= probe) and are rate limited.
- **Off-path injection and hijacking.** Sequence numbers are 32-bit and start from a value derived from `secure_gmtp_sequence_number()` in the kernel; an off-path attacker who learns the flowname and ports could still inject DATA, RESET or CLOSE. The PATH_TOKEN (Section 7.4) stops off-path migration of a connection but does not authenticate packets. On-path attackers can read and change everything.
- **Forged relay control.** REGISTER, ELECT_*, DELEGATE and ROUTE_NOTIFY are unauthenticated; a forged DELEGATE can move clients to an attacker's relay. Deployments on untrusted networks SHOULD restrict which relays a client accepts (configured relay identities).
- **Open relay.** TARGET lets a client ask a relay to contact any server. Relays MUST apply an allow list or authentication before acting on TARGET (Section 8.2.1).
- **Discovery.** RELAYQUERY replies on a local link can be spoofed by any host on that link.
- **Privacy.** The flowname identifies the content and is visible to every on-path observer, as natively.
- **Integrity.** The mandatory UDP checksum and the optional Shim Checksum detect corruption, not tampering.
- **Follow-up: confidentiality and authentication.** A later document should define GMTP-UDP over DTLS 1.3 [RFC9147] for unicast legs (client to relay, relay to relay, relay to server). DTLS records start with octets 20..63 (and the DTLS 1.3 unified header with 0b001xxxxx), so they can share the port with the shim (first octet 0x0E) through the [RFC9443] demultiplexer. DTLS does not cover the multicast channel; that needs group keying and is out of scope.

## 12. Port and service-name plan (normative for implementations; IANA steps need Leandro's approval)

Facts (IANA "Service Name and Transport Protocol Port Number Registry", checked 2 Dec 2026): no service name "gmtp" is registered; DCCP-UDP holds UDP 6511 (`dccp-udp`, [RFC6773]) and SCTP-over-UDP holds UDP 9899 (`sctp-tunneling`, [RFC6951]).

**Phase A, now (no IANA action).**
- No default listening port in released software (Section 6.2). Endpoints are configured or advertised.
- Tests and CI use the lab port 61230 (Section 6.2).
- The `gmtp+udp://host:port/flowname` URI and the configuration of libgmtp and relayd name the port explicitly.

**Phase B, after this spec is merged and Leandro approves the request in his own words.**
1. Prepare the request with the fields of [RFC6335] Section 8.1.1: Service Name `gmtp`; Transport Protocol UDP; Assignee and Contact (Leandro Melo de Sales, with the address he chooses); Description "Global Media Transmission Protocol over UDP"; Reference this document (a stable public URL of the merged version); Port Number: one User Port (1024-49151), with the explanation that RFC 6335 requires for a User Port: relays and gateways must be reachable without out-of-band port advertisement, like DCCP-UDP's 6511 for a system-wide daemon ([RFC6773] Section 3.8), and Dynamic Ports cannot be service identifiers; it must also state that the protocol uses multicast (Section 8.4).
2. Alternative with a lower bar: register only the service name `gmtp` for UDP (no port), which is enough for DNS SRV (Section 8.2.3).
3. Submit through the IANA ports and services form (https://www.iana.org/form/ports-services); the request goes to Expert Review ([RFC6335] Section 8.1.2).
4. When assigned, update Section 6.2 to make the assigned port the default for system-wide daemons (relayd, gateway), keep ephemeral ports for applications, as [RFC6773] Section 3.8 does, and record the registry row in `docs/` like `docs/iana-protocol-100.md` (#59).

Nobody contacts IANA before step 1 is approved by Leandro.

## 13. Test vectors (informative)

`tests/vectors/gmtp-over-udp/vectors.json` holds 47 vectors: **two per packet type for all 21 types** (variant a: typical values, C=0, no options; variant b: edge values, C=1, and options where they apply: PATH_TOKEN and TARGET on REQUEST-b and REGISTER-b, ORIGIN on DATA-b, ADDR6 on RELAYQUERY_REPLY-b), plus five control messages (KEEPALIVE-a, KEEPALIVE-b with PATH_TOKEN, PROBE-a padded to 1200 octets, PROBE_ACK-a, COOKIE_ECHO-a). Each vector has the decoded fields, `native_ip_payload_hex` (the IP payload of the same packet in native GMTP) and `udp_payload_hex` (shim + inner packet).

- `gen_vectors.c` builds the inner bytes with the **real uapi structs**, assigning fields as `output.c` does, and refuses to run on a big-endian host.
- `check_vectors.py` re-encodes every vector from its fields using only the tables of Sections 4 and 5 (no structs), checks that the result equals the struct bytes, decodes and validates the shim and inner packet (Sections 4.4, 5.4), verifies the Shim Checksum, and checks that each of the 21 types has at least two vectors.
- `regen.sh` builds and runs both; `regen.sh --check` fails if `vectors.json` is out of date. #67 should run `regen.sh --check` in CI and feed `udp_payload_hex` and `native_ip_payload_hex` to the core codec's unit and fuzz tests.

Annotated examples (hex, from `vectors.json`):

**REQUEST-a** (UDP payload, 44 octets):

```
0e 47 10 02 01 00 00 00                      shim: magic 0e47, SVer 1, K=0 C=0, Shim Len 2 words, Profile 1, rsv 0, csum 0
01                                           version 1, type 0 (REQUEST)
00                                           padding
24 00                                        hdrlen 36 (LE)
40 00                                        server_rtt 64 ms (LE), P=0 R=0
c0 30                                        sport 49200 (BE)
07 d0                                        dport 2000 (BE)
00 00                                        padding
01 00 00 00                                  seq 1 (LE)
48 e8 01 00                                  transm_r 125000 B/s (LE)
10 17 1e 25 2c 33 3a 41 48 4f 56 5d 64 6b 72 79   flowname
```

**DATA-a** (inner bytes; `21` = version 1 | type 8 << 2; hdrlen 40; `e8 03 00 00` = tstamp 1000 LE; then 16 media octets):

```
0e47100201000000 210028004000c03007d000000900000048e8010010171e252c333a41484f565d646b7279 e8030000 474e555c636a71787f868d949ba2a9b0
```

**REQUEST-b** (shim with options, C=1):

```
0e 47 14 07 01 00 89 55                      SVer 1, C=1, Shim Len 7 words (28 octets), Profile 1, checksum 0x8955
03 0a de ad be ef 01 23 45 67                PATH_TOKEN deadbeef01234567
04 0a 04 00 ef 2e c0 00 02 01                TARGET IPv4, UDP 61230, 192.0.2.1
01002400ff3f07d0ef320000d4c3b2a104030201f0f7fe050c131a21282f363d444b5259
                                             REQUEST, server_rtt 4095, P=1, R=1, sport 2000, dport 61234
```

**KEEPALIVE-a** (control message, 20 octets):

```
0e 47 18 05 00 00 00 00                      SVer 1, K=1, Shim Len 5, Profile 0
02 0a 00 00 11 22 33 44 00 00                KEEPALIVE kind 0, nonce 0x11223344, size 0
00 00                                        PAD1 PAD1
```

## 14. Notes for GMTP-CTO and GMTP-REV, open questions (informative)

Findings from reading the code at `origin/main` 1b37d38 while writing this spec. Each needs its own issue or a line in an existing one; none blocks GMTP-UDP.

- **N1, byte order (for #61, #67).** Profile 1 is little-endian for `seq`, `transm_r`, timestamps, `hdrlen` and `server_rtt`, and big-endian for ports and addresses, because the kernel assigns host-order values to `__be32` fields. Two kernels of different endianness would not interoperate today. The portable core must encode Profile 1 byte by byte (Section 5.2) and must not use the bit-field structs. Decision for Leandro and CTO: keep Profile 1 as the only format for v1 (recommended, it is what every experiment used) and define network-order Profile 2 later with GMTP v2.
- **N2, no transport checksum on native GMTP.** Native GMTP packets have no integrity check above the link layer (`gmtp_check_packet()` sets `skb->csum` but nothing verifies a checksum). Profile 2 should carry one.
- **N3, `version` is never checked** on receipt. Section 5.4 requires the check for GMTP-UDP; the kernel should add it.
- **N4, pointer bug in `gmtp_inter_build_register()`** (`gmtp/common/net/gmtp/gmtp-inter/build.c`, line 575 at 1b37d38): `gr = (struct gmtp_hdr_register*) gh + sizeof(struct gmtp_hdr);` advances by 36 x 16 = 576 octets instead of 36, so the `relay_id` is written outside the header (and possibly outside the skb data). It should be `(struct gmtp_hdr_register *)((u8 *)gh + sizeof(struct gmtp_hdr))`, as `gmtp_hdr_register()` does. The function is called from `gmtp/common/net/gmtp/gmtp-inter/ucc.c`.
- **N5, MSS ignores the variable part.** `gmtp_sync_mss()` subtracts only the 36-octet fixed header (`FIXME Account variable part of GMTP Header`), so a full-size DATA packet is 4 octets over the PMTU. GMTP-UDP's limit (Section 6.5) subtracts it.
- **N6, relay list.** Readers of the relay list exist (`hash/hash_server.c`), but I found no code path that appends a relay entry to a REGISTER_REPLY or ROUTE_NOTIFY in transit; CTO to confirm whether that part of the thesis design is unimplemented.
- **N8, browser codec disagrees with the kernel wire format (for #115, #67).** `app/web/src/gmtp-wire.mjs` (merged to `main` in PR #122 after this branch was cut) encodes the fixed header as the 32-octet, all-network-order layout of the uapi ASCII diagram and states that it must stay byte-identical to the C core. The kernel actually emits the 36-octet Profile 1 layout of Section 5.2 (little-endian `seq`, `transm_r`, timestamps, `hdrlen` and `server_rtt`; padding at octets 1 and 10..11). A browser node using that codec would not interoperate with a kernel node or with GMTP-UDP Profile 1. Recommended fix: make `gmtp-wire.mjs` encode Profile 1 and test it against `tests/vectors/gmtp-over-udp/vectors.json`; alternatively register its layout as a separate profile, which this document does not do.
- **N7, uapi diagram.** The ASCII diagram in `include/uapi/linux/gmtp.h` shows a 32-octet header; it should be replaced by the table of Section 5.2 when the header moves to `core/` (#61).
- **Q1.** Is the lab port 61230 acceptable to CTO for CI, or should CI always use ephemeral ports?
- **Q2.** Should the Shim Checksum be mandatory (C=1 always) instead of RECOMMENDED for control and optional for DATA? Cost is one pass over each datagram in user space.
- **Q3.** Is the unicast tree the right default for relayd (#65), with UDP multicast opt-in per domain?

## 15. References

Every RFC below was checked on the RFC Editor site (https://www.rfc-editor.org/) on 2 Dec 2026; titles are as published.

### 15.1 Normative

- [RFC768] Postel, J., "User Datagram Protocol", STD 6, RFC 768, August 1980. https://www.rfc-editor.org/rfc/rfc768
- [RFC1071] Braden, R., Borman, D., and C. Partridge, "Computing the Internet checksum", RFC 1071, September 1988. https://www.rfc-editor.org/rfc/rfc1071
- [RFC2119] Bradner, S., "Key words for use in RFCs to Indicate Requirement Levels", BCP 14, RFC 2119, March 1997. https://www.rfc-editor.org/rfc/rfc2119
- [RFC4787] Audet, F., Ed., and C. Jennings, "Network Address Translation (NAT) Behavioral Requirements for Unicast UDP", BCP 127, RFC 4787, February 2007. https://www.rfc-editor.org/rfc/rfc4787
- [RFC6335] Cotton, M., Eggert, L., Touch, J., Westerlund, M., and S. Cheshire, "Internet Assigned Numbers Authority (IANA) Procedures for the Management of the Service Name and Transport Protocol Port Number Registry", BCP 165, RFC 6335, August 2011. https://www.rfc-editor.org/rfc/rfc6335
- [RFC8085] Eggert, L., Fairhurst, G., and G. Shepherd, "UDP Usage Guidelines", BCP 145, RFC 8085, March 2017. https://www.rfc-editor.org/rfc/rfc8085
- [RFC8174] Leiba, B., "Ambiguity of Uppercase vs Lowercase in RFC 2119 Key Words", BCP 14, RFC 8174, May 2017. https://www.rfc-editor.org/rfc/rfc8174
- [RFC8200] Deering, S. and R. Hinden, "Internet Protocol, Version 6 (IPv6) Specification", STD 86, RFC 8200, July 2017. https://www.rfc-editor.org/rfc/rfc8200
- [RFC8899] Fairhurst, G., Jones, T., Tüxen, M., Rüngeler, I., and T. Völker, "Packetization Layer Path MTU Discovery for Datagram Transports", RFC 8899, September 2020. https://www.rfc-editor.org/rfc/rfc8899

### 15.2 Informative

- [RFC1191] Mogul, J. and S. Deering, "Path MTU discovery", RFC 1191, November 1990. https://www.rfc-editor.org/rfc/rfc1191
- [RFC2365] Meyer, D., "Administratively Scoped IP Multicast", BCP 23, RFC 2365, July 1998. https://www.rfc-editor.org/rfc/rfc2365
- [RFC2782] Gulbrandsen, A., Vixie, P., and L. Esibov, "A DNS RR for specifying the location of services (DNS SRV)", RFC 2782, February 2000. https://www.rfc-editor.org/rfc/rfc2782
- [RFC3692] Narten, T., "Assigning Experimental and Testing Numbers Considered Useful", BCP 82, RFC 3692, January 2004. https://www.rfc-editor.org/rfc/rfc3692
- [RFC4086] Eastlake 3rd, D., Schiller, J., and S. Crocker, "Randomness Requirements for Security", BCP 106, RFC 4086, June 2005. https://www.rfc-editor.org/rfc/rfc4086
- [RFC4291] Hinden, R. and S. Deering, "IP Version 6 Addressing Architecture", RFC 4291, February 2006. https://www.rfc-editor.org/rfc/rfc4291
- [RFC4340] Kohler, E., Handley, M., and S. Floyd, "Datagram Congestion Control Protocol (DCCP)", RFC 4340, April 2006. https://www.rfc-editor.org/rfc/rfc4340
- [RFC5348] Floyd, S., Handley, M., Padhye, J., and J. Widmer, "TCP Friendly Rate Control (TFRC): Protocol Specification", RFC 5348, September 2008. https://www.rfc-editor.org/rfc/rfc5348
- [RFC6773] Phelan, T., Fairhurst, G., and C. Perkins, "DCCP-UDP: A Datagram Congestion Control Protocol UDP Encapsulation for NAT Traversal", RFC 6773, November 2012. https://www.rfc-editor.org/rfc/rfc6773
- [RFC6935] Eubanks, M., Chimento, P., and M. Westerlund, "IPv6 and UDP Checksums for Tunneled Packets", RFC 6935, May 2013. https://www.rfc-editor.org/rfc/rfc6935
- [RFC6936] Fairhurst, G. and M. Westerlund, "Applicability Statement for the Use of IPv6 UDP Datagrams with Zero Checksums", RFC 6936, May 2013. https://www.rfc-editor.org/rfc/rfc6936
- [RFC6951] Tuexen, M. and R. Stewart, "UDP Encapsulation of Stream Control Transmission Protocol (SCTP) Packets for End-Host to End-Host Communication", RFC 6951, May 2013. https://www.rfc-editor.org/rfc/rfc6951
- [RFC7983] Petit-Huguenin, M. and G. Salgueiro, "Multiplexing Scheme Updates for Secure Real-time Transport Protocol (SRTP) Extension for Datagram Transport Layer Security (DTLS)", RFC 7983, September 2016. https://www.rfc-editor.org/rfc/rfc7983
- [RFC8201] McCann, J., Deering, S., Mogul, J., and R. Hinden, Ed., "Path MTU Discovery for IP version 6", STD 87, RFC 8201, July 2017. https://www.rfc-editor.org/rfc/rfc8201
- [RFC8489] Petit-Huguenin, M., Salgueiro, G., Rosenberg, J., Wing, D., Mahy, R., and P. Matthews, "Session Traversal Utilities for NAT (STUN)", RFC 8489, February 2020. https://www.rfc-editor.org/rfc/rfc8489
- [RFC9000] Iyengar, J., Ed., and M. Thomson, Ed., "QUIC: A UDP-Based Multiplexed and Secure Transport", RFC 9000, May 2021. https://www.rfc-editor.org/rfc/rfc9000
- [RFC9147] Rescorla, E., Tschofenig, H., and N. Modadugu, "The Datagram Transport Layer Security (DTLS) Protocol Version 1.3", RFC 9147, April 2022. https://www.rfc-editor.org/rfc/rfc9147
- [RFC9443] Aboba, B., Salgueiro, G., and C. Perkins, "Multiplexing Scheme Updates for QUIC", RFC 9443, July 2023. https://www.rfc-editor.org/rfc/rfc9443
- [IANA-PORTS] IANA, "Service Name and Transport Protocol Port Number Registry". https://www.iana.org/assignments/service-names-port-numbers/service-names-port-numbers.xhtml
- [IANA-PROTO] IANA, "Assigned Internet Protocol Numbers". https://www.iana.org/assignments/protocol-numbers/protocol-numbers.xhtml
- [LINUX-SYSCTL] The Linux kernel documentation, "IP Sysctl" (`ip_local_port_range`). https://docs.kernel.org/networking/ip-sysctl.html
- [MS-PORTS] Microsoft, "The default dynamic port range for TCP/IP has changed since Windows Vista and in Windows Server 2008". https://learn.microsoft.com/en-us/troubleshoot/windows-server/networking/default-dynamic-port-range-tcpip-chang
