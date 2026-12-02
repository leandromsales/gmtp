# GMTP over UDP (GMTP-UDP): wire format and encapsulation

| | |
| --- | --- |
| Status | Draft 2, for GMTP-REV re-review (addresses review v1 of PR #125, items 1-16). Normative once merged. |
| Issue | [#62](https://github.com/leandromsales/gmtp/issues/62) (epic [#58](https://github.com/leandromsales/gmtp/issues/58), milestone M0) |
| Depends on | #60 (shared-core ADR). Implemented by #64 (libgmtp), #65 (relayd and gateway); vectors consumed by #67; IPv6 work in #63; protocol number in #59 |
| Wire source of truth | `linux/patches/host-linux-net-next-latest/include/uapi/linux/gmtp.h` (identical to the ns-3 copy), `include/linux/gmtp.h` of the same patch, and the senders in `gmtp/common/net/gmtp/output.c`, `gmtp/common/net/gmtp/gmtp-inter/build.c` and `gmtp/host/net/gmtp/proto.c`, at `origin/main` 1b37d38 (no diff in these files up to 82398e5) |
| Test vectors | `tests/vectors/gmtp-over-udp/` (`vectors.json`, generator `gen_vectors.c`, independent checker `check_vectors.py`, `regen.sh`) |

Sections 2, 4 to 10 and 12 are **normative**. Sections 1, 3, 11, 13 and 14 are **informative**. Section 15 lists the references, split into normative and informative. Each section heading says which it is.

## Contents

1. Introduction (informative)
2. Conventions and terminology (normative)
3. Overview (informative)
4. GMTP-UDP shim header (normative)
5. Inner Profile 1: the GMTP v1 wire layout (normative)
6. Use of UDP: ports, checksums, demultiplexing, MTU, ICMP (normative)
7. NAT traversal, keepalive and rebinding (normative)
8. Mapping GMTP functions onto UDP (normative)
9. Interoperation with native GMTP on IP protocol 100 (and 254) (normative)
10. IPv6 (normative)
11. Security considerations (informative; the requirements it mentions are stated in Sections 6 to 8)
12. Port and service-name plan (normative for implementations; IANA steps need Leandro's approval)
13. Test vectors (informative)
14. Notes for GMTP-CTO and GMTP-REV, open questions (informative)
15. References (normative and informative lists)

---

## 1. Introduction (informative)

GMTP today runs directly on IP with protocol number 254 (`IPPROTO_GMTP` in `app/include/gmtp.h` and `linux/patches/*/registration.diff`); #59 moves it to the IANA-assigned value 100 [IANA-PROTO]. A native IP protocol needs kernel code (or raw sockets with administrator rights) on every host, and most NATs and firewalls drop protocols other than TCP, UDP and ICMP. The user-space ports of the multi-OS program (Windows, Apple, Android, FreeBSD user space, embedded, Linux user space) therefore need GMTP carried in UDP.

This document specifies that encapsulation, GMTP-UDP. It follows the approach of DCCP-UDP [RFC6773] (DCCP is [RFC4340]): the transport header is carried after a UDP header, the transport ports stay inside, and the UDP checksum protects the datagram. It borrows from QUIC [RFC9000] for address validation and path validation, and from DPLPMTUD [RFC8899] for path MTU. Unlike DCCP-UDP, it adds a small 8-octet shim in front of the GMTP header, because the GMTP v1 header has no checksum, no magic value, and a first octet that collides with STUN, ZRTP, DTLS, TURN and QUIC in the [RFC9443] demultiplexing ranges (Section 4.1 explains why).

The GMTP bytes inside the shim are the bytes that a native GMTP host puts after the IP header, with three exceptions that a gateway (Section 9) applies: legacy packets with version 0 are normalized to version 1 (Section 5.2), relays rewrite GMTP ports on the unicast tree and on the reporter channel (Sections 8.4 and 8.5), and addresses that do not cross realms are rewritten (Section 9.3). Everything else is carried without re-encoding.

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
- **Rule id**: the short name of a receive check (S1..S10, O1..O6, P1..P7, A1) in Section 4.4. Test vectors (Section 13) name the rule that discards them.
- **Wire field byte orders**: "BE" is network byte order (most significant octet first); "LE" is little-endian. All shim fields are BE.

## 3. Overview (informative)

### 3.1 Packet layout

```
+-----------------------------------+
|   IPv4 or IPv6 header             |  20+ / 40+ octets
+-----------------------------------+
|   UDP header [RFC768]             |  8 octets, checksum always sent (6.3)
+-----------------------------------+
|   GMTP-UDP shim (Section 4)       |  8 octets + options (multiple of 4),
|                                   |  end-to-end Shim Checksum mandatory
+-----------------------------------+
|   GMTP fixed header (Profile 1)   |  36 octets          \
+-----------------------------------+                      |  the IP payload of a
|   GMTP variable part (by type)    |  0..2011 octets      |  native GMTP packet,
+-----------------------------------+                      |  except as listed in
|   GMTP payload (media)            |  rest of datagram   /   Section 1
+-----------------------------------+
```

### 3.2 Deployment modes

1. **End to end over UDP.** Client, relays and server all run libgmtp (#64) or relayd (#65).
2. **Mixed.** A gateway (Section 9) joins a native GMTP network (kernel module, ns-3/DCE) to GMTP-UDP endpoints.
3. **Behind NAT.** Clients sit behind NAT and reach a relay or server with a public UDP endpoint (Section 7). Traffic between two clients (client to reporter) goes through their relay (Section 8.5).

Native GMTP relays are on-path interceptors: they see the client's Request because it is sent with TTL 1 (`hook_func_gmtp_out()` in `gmtp/host/net/gmtp/ipv4.c`) and they hook netfilter. A UDP datagram is not intercepted by routers, so GMTP-UDP makes relay discovery explicit (Section 8.2).

## 4. GMTP-UDP shim header (normative)

### 4.1 Why a shim

The GMTP v1 header (Section 5) has three properties that make "UDP header then GMTP header" (the DCCP-UDP layout) unsafe:

1. It has **no checksum** field. Over native IP, a GMTP packet has no transport-level integrity check at all.
2. Its first octet is `version | type << 2` (Section 5.2), that is `1 + 4 x type` for version 1 and `4 x type` for the version-0 packets that the kernel also emits (Section 5.2, note N9). These values fall into every range of the [RFC7983] demultiplexer as updated by [RFC9443] (Figure 3 of RFC 9443): types 0..3 (`0x01`, `0x05`, `0x09`, `0x0D`, and `0x00`..`0x0C` with version 0) read as STUN (0..3, [RFC8489] Section 5) or are dropped (4..15); type 4 reads as ZRTP (16..19); types 5..15 as DTLS (20..63); types 16..19 as TURN channels (64..79); type 20 as QUIC (80..127). A port shared with any of those protocols cannot carry bare GMTP.
3. It has **no magic or version** that a receiver can check cheaply before parsing, and no room for UDP-specific data (path token, target address, IPv6 addresses, channel handles) without changing the v1 layout.

The shim fixes all three without touching the inner layout.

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
| 0 | Magic0 | `0x0E`. This value is in the range 4..15 that [RFC9443] Figure 3 maps to DROP: a standard RFC 7983/9443 demultiplexer drops GMTP-UDP datagrams. No other protocol in that scheme uses it, so a GMTP-aware demultiplexer can recognise GMTP-UDP before the standard one runs (Section 4.4, step 1). Sharing a UDP port with STUN, DTLS, TURN, ZRTP or QUIC is only possible with such a demultiplexer. |
| 1 | Magic1 | `0x47` (ASCII "G"). |
| 2, bits 7..4 | SVer | Shim version. This document defines **1**. |
| 2, bit 3 | K | Control message. K=1: there is no inner packet; Inner Profile MUST be 0; the datagram is processed by Section 7. K=0: Inner Profile MUST NOT be 0. |
| 2, bit 2 | C | Shim Checksum present. In SVer 1, C **MUST be 1** on every datagram, over IPv4 and IPv6 (Section 6.3.2). The bit exists so that a later shim version can define checksum-less operation; SVer 1 does not. |
| 2, bits 1..0 | reserved | MUST be sent as 0. |
| 3 | Shim Len | Length of the shim including options, in 4-octet words. Minimum 2 (no options), maximum 255 (1020 octets). |
| 4 | Inner Profile | `0x00` = none (only with K=1). `0x01` = GMTP v1 legacy layout (Section 5). `0x02`..`0xFF` reserved. |
| 5 | Reserved | MUST be sent as 0. |
| 6..7 | Shim Checksum | BE. The Internet checksum of Section 6.3.2. |
| 8.. | Options | Section 4.3. |

The receive checks for these fields are in Section 4.4 (rules S1..S10). The inner packet starts at octet `Shim Len x 4` and runs to the end of the UDP payload. Its length is `UDP length - 8 - Shim Len x 4`; there is no separate length field, as in [RFC6773].

### 4.3 Options

Options use a type-length-value format. **Type** is one octet. For every type except PAD1, the next octet is **Length**, the total length of the option in octets including Type and Length (so Length >= 2). Bit 7 of Type is the **skip bit**: a receiver that does not understand an option with the skip bit set MUST ignore it; a receiver that does not understand an option with the skip bit clear MUST discard the datagram (rule O2). Options MAY appear in any order. An option type that is not marked "repeatable" MUST NOT appear more than once (rule O3). The options area MUST be padded with PAD1 or PADN so that the shim is a multiple of 4 octets. All other type values are reserved for future versions of this document.

| Type | Name | Length | Value (rule O4 checks the format) | Allowed in (rule O5) |
| --- | --- | --- | --- | --- |
| 0x00 | PAD1 | (none, 1 octet) | none | any datagram (repeatable) |
| 0x01 | PADN | 2..255 | Length-2 octets, sent as zero, ignored | any datagram (repeatable) |
| 0x02 | KEEPALIVE | 10 | Kind (1 octet): 0 keepalive, 1 probe, 2 probe-ack, other values invalid; Reserved (1 octet, 0); Nonce (4 octets, BE); Size (2 octets, BE): for probe and probe-ack the probed UDP payload size, for Kind 0 it MUST be 0 | K=1 only, exactly once (rule O6) |
| 0x03 | PATH_TOKEN | 10 | 8-octet token chosen by the connection initiator (Section 7.4) | any datagram |
| 0x04 | TARGET | 10 (IPv4) or 22 (IPv6) | Family (1 octet: 4 or 6, and Length MUST match it); Reserved (1 octet, 0); UDP port (2 octets, BE, not 0); address (4 or 16 octets, BE) | K=0, inner type REQUEST (0) or REGISTER (3) |
| 0x05 | ADDR6 | 20 | Field id (1 octet, Section 10.2); Index (1 octet); IPv6 address (16 octets) | K=0; the field id decides the types (Section 10.2, rule A1) (repeatable) |
| 0x06 | COOKIE | 10 | 8-octet address-validation cookie (Section 7.3) | any datagram |
| 0x07 | CHANNEL | 4 | Handle (2 octets, BE, not 0): the relay-side GMTP port of a reporter-channel hop; it MUST equal the inner `sport` or `dport` (Section 8.5) | K=0, inner type ACK (9), ELECT_REQUEST (14), ELECT_RESPONSE (15), CLOSE (16) or RESET (17) |
| 0x08 | UNICAST | 2 | none: the sender asks for the unicast tree (Section 8.4) | K=0, inner type REQUEST (0) |
| 0x84 | ORIGIN | 8 (IPv4) or 20 (IPv6) | Family (1 octet: 4 or 6, and Length MUST match it); IP protocol (1 octet: 100, 254, or 17 for UDP); original source address | any datagram; set by a gateway (Section 9); informational, skip bit set; ignored in K=1 |

An option that appears in a datagram where the last column does not allow it MUST cause the datagram to be discarded (rule O5). Unknown options with the skip bit set are allowed anywhere and ignored.

### 4.4 Receive processing

A receiver processes a UDP datagram that arrives on a GMTP-UDP socket in the order below. The first check that fails decides the outcome: the datagram is discarded silently, a counter SHOULD be incremented per rule id, and the receiver MUST NOT send a RESET or any other reply for it. Implementations MUST give the same accept or discard result as this procedure; the order matters only for the rule id reported in counters and test vectors (Section 13), and the test vectors check it.

**Step 0, UDP and demultiplexing.**

1. If the platform exposes the UDP checksum field, apply Section 6.3.1.
2. If the endpoint shares the UDP port with STUN, DTLS, TURN, ZRTP or QUIC, it MUST check for Magic0 = `0x0E` first. A datagram whose first octet is not `0x0E` goes to the [RFC9443] demultiplexer; one whose first octet is `0x0E` is processed below. On a port that carries only GMTP-UDP, every datagram is processed below.

**Shim (Section 4.2).**

| Rule | Discard if |
| --- | --- |
| S1 | UDP payload length < 8 |
| S2 | octets 0..1 are not `0x0E 0x47` |
| S3 | SVer != 1 |
| S4 | either reserved flag bit (octet 2, bits 1..0) is 1 |
| S5 | octet 5 is not 0 |
| S6 | Shim Len < 2, or Shim Len x 4 > UDP payload length |
| S7 | C = 0 |
| S8 | the Shim Checksum (Section 6.3.2) does not verify |
| S9 | K = 1 and Inner Profile != 0, or K = 0 and Inner Profile = 0 |
| S10 | K = 0 and the Inner Profile is not implemented (in this document: any value other than 1) |

**Options (Section 4.3).**

| Rule | Discard if |
| --- | --- |
| O1 | option syntax: an option header is truncated, Length < 2, or an option runs past Shim Len x 4 |
| O2 | an option with an unknown type and the skip bit clear |
| O3 | a known option that is not repeatable (anything except PAD1, PADN and ADDR6) appears twice |
| O4 | a known option has the wrong Length or an invalid value: KEEPALIVE Length != 10, Kind > 2, Reserved != 0, or Kind 0 with Size != 0; PATH_TOKEN or COOKIE Length != 10; TARGET with Family not 4 or 6, Length not 10 (Family 4) or 22 (Family 6), Reserved != 0 or port 0; ADDR6 Length != 20; ORIGIN with Family not 4 or 6 or Length not 8 (Family 4) or 20 (Family 6); CHANNEL Length != 4 or handle 0; UNICAST Length != 2 |
| O6 | K = 1 and the datagram does not carry exactly one KEEPALIVE |

If K = 1, the receiver then applies rule O5 to the options (only PAD1, PADN, KEEPALIVE, PATH_TOKEN, COOKIE, ORIGIN and unknown skip-bit options are allowed; ORIGIN is ignored) and processes the control message (Section 7). Octets after the shim are a probe body and MUST be ignored. Nothing else applies.

**Inner packet, K = 0 (Section 5.4 defines P1..P7).** P1 inner length, P2 version, P3 type, P4 padding bits, P5 hdrlen, P6 relay list.

**Option context and IPv6 fields.**

| Rule | Discard if |
| --- | --- |
| O5 | an option appears in a datagram where Section 4.3 does not allow it: KEEPALIVE with K = 0; TARGET outside REQUEST and REGISTER; UNICAST outside REQUEST; CHANNEL outside types 9, 14, 15, 16, 17, or with a handle that is neither the inner `sport` nor `dport` |
| A1 | an ADDR6 option is invalid for the packet (Section 10.2): unknown or reserved field id (0, 3, or > 5); field id not allowed for the inner type; Index out of range; the IPv4 field it replaces is not 0.0.0.0; the same (field id, Index) twice; field id 5 with no relay entry in the payload |

**Last.** P7: the inner type is not implemented by the endpoint (Section 5.4). Then the packet goes to stage 3 of demultiplexing (Section 6.4).

## 5. Inner Profile 1: the GMTP v1 wire layout (normative)

### 5.1 Scope and origin

Profile 1 is the byte image that the existing GMTP implementation (Linux host kernel and ns-3/DCE library) emits. It is fixed by the C structs in `include/uapi/linux/gmtp.h` together with the way the senders assign them. This section turns that into an explicit byte table, so that a portable codec (#61) can produce the same bytes on any compiler and any CPU without using C bit-fields.

Four facts about the real layout matter and differ from the ASCII diagram in the uapi header or from what one might expect:

1. **The fixed header is 36 octets, not 32.** The struct mixes `__u8` and `__be16` bit-fields; GCC does not let a bit-field cross the boundary of its declared type, so `hdrlen` starts at octet 2 and `server_rtt` at octet 4, and alignment inserts padding at octets 1 and 10..11. The kernel already says so: `GMTP_FIXED_HDR_LEN 36 /* theoretically: 32 bytes, In fact: 36 bytes */` (`gmtp/host/net/gmtp/gmtp.h`).
2. **Mixed byte order.** Ports and IPv4 addresses are stored in network order (they come from `inet_sport`, `iph->saddr`, `htonl()`), but `seq`, `transm_r`, `tstamp`, `orig_tstamp`, `hdrlen` and `server_rtt` are assigned in host order (`gh->seq = gcb->seq`, `gh->transm_r = (__be32) gp->tx_media_rate` in `output.c`). On every platform GMTP has run on so far (x86-64 and the ns-3/DCE x86-64 build) host order is little-endian, so these fields are **little-endian on the wire**.
3. **The version field is not always sent.** `gh->version = GMTP_VERSION` is set only in `gmtp_transmit_skb()` (`gmtp/common/net/gmtp/output.c:89`) and in some builders of `gmtp/common/net/gmtp/gmtp-inter/build.c` (lines 67, 102, 211, 564, 629). The builders below zero the header with `gmtp_zeroed_hdr()` and never set `version`, so their packets carry **version 0**:
   - `gmtp_make_register_reply()` (`output.c:225-270`, sent by `gmtp/host/net/gmtp/ipv4.c:380-388`): the server's reply to every REGISTER;
   - `gmtp_make_register_reply_open()` (`output.c:291-300`, sent by `input.c:676-679`);
   - `gmtp_make_delegate()` (`output.c:361-375`);
   - `gmtp_ctl_make_reset()` (`output.c:400`), `gmtp_ctl_make_elect_response()` (`output.c:605`) and `gmtp_ctl_make_ack()` (`output.c:639`), sent by `ipv4.c:422-440`.

   Other builders copy the received header and inherit its version: `gmtp_make_route_notify()` (`output.c:310-330`, a `memcpy` of the received header) and, in `build.c`, the RESET and CLOSE builders and `gmtp_inter_make_register()` and `gmtp_inter_make_delegate_reply()`, which build in place. So version 0 also propagates. This was checked in the code; no packet capture was available (Section 14, N9).
4. **No checksum and no version check.** The header has no checksum field, and `gmtp_check_packet()` (`gmtp/common/net/gmtp/input.c`) does not check `version`.

The layout was verified by compiling the real uapi header (GCC 14.2 and clang 19, x86-64) and writing each field alone (`tests/vectors/gmtp-over-udp/gen_vectors.c` has `_Static_assert`s on every struct size). Profile 1 is **defined** as that little-endian image. An implementation on a big-endian CPU MUST encode Profile 1 with explicit byte operations, not with the structs.

### 5.2 Fixed header (36 octets)

```
 0                   1                   2                   3
 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
| octet 0: ver, |   octet 1:    | octets 2..3: hdrlen            |
| type, pad     |   padding     | (11 bits of an LE word)        |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
| octets 4..5: server_rtt (12   | octets 6..7: sport (BE)        |
| bits of an LE word), P, R     |                                |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
| octets 8..9: dport (BE)       | octets 10..11: padding         |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                 octets 12..15: seq (32 bits, LE)               |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|               octets 16..19: transm_r (32 bits, LE)            |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|            octets 20..35: flowname (16 octets, opaque)         |
|                              ...                               |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
```

The diagram shows which octets hold which field; the bit positions inside octets 0..5 are in the table, which is authoritative. "bit 0" is the least significant bit of the octet.

| Octet | Bits | Field | Encoding |
| --- | --- | --- | --- |
| 0 | 1..0 | version | A GMTP-UDP sender MUST send 1 (`GMTP_VERSION`). A receiver MUST accept 0 and 1 and treat them identically, as GMTP v1 (0 is what the legacy kernel builders of Section 5.1 send). Values 2 and 3 are rule P2. A gateway rewrites 0 to 1 (Section 9.2). |
| 0 | 6..2 | type | packet type, Section 5.3; 0..20 valid. |
| 0 | 7 | padding | MUST be 0. |
| 1 | all | padding | MUST be 0. |
| 2..3 | 10..0 of the LE 16-bit word | hdrlen | total GMTP header length in octets (fixed + variable + relay list), 36..2047. Bits 15..11 of the word MUST be 0. A sender MUST set it to exactly that length. Section 5.4 (P5) says how a receiver treats a larger value. |
| 4..5 | 11..0 of the LE 16-bit word | server_rtt | server RTT in ms. Senders SHOULD saturate at 4095 (`TO_U12`, as `gmtp_transmit_skb()` does in `output.c:94-95`). Legacy kernel senders that assign the RTT directly (`output.c:368`, `build.c:572`) wrap modulo 4096, so receivers MUST NOT treat a small value as an error. |
| 5 | 4 | P (pull) | 1 = the packet belongs to the pull mode of the thesis design (types 12 and 13). No kernel code sets or reads it today. Senders SHOULD send 0 except in pull mode; receivers MUST ignore it. |
| 5 | 5 | R (relay) | 1 = built by a relay (`gh->relay = 1` in `build.c` and `output-inter.c`). Informational; receivers MUST NOT reject either value. |
| 5 | 7..6 | padding | MUST be 0. |
| 6..7 | | sport | GMTP source port, BE. |
| 8..9 | | dport | GMTP destination port, BE. |
| 10..11 | | padding | MUST be 0. |
| 12..15 | | seq | sequence number, LE (low 32 bits of the 64-bit counters `gss`/`gsr`). |
| 16..19 | | transm_r | transmission rate in bytes/s, LE. |
| 20..35 | | flowname | 16 opaque octets (`GMTP_FLOWNAME_LEN`). |

Senders MUST set every padding bit to 0. Receivers MUST discard a packet whose padding bits are not 0 (rule P4; this keeps the padding available for a later profile and catches decoders that disagree on the layout).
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

Padding octets inside variable parts MUST be sent as 0 and SHOULD be ignored on receipt (the kernel zeroes them with `gmtp_zeroed_hdr()`; ignoring keeps interoperability with older senders that copy a received header, as `gmtp_inter_make_route_hdr()` does). Rule P4 applies only to the fixed-header padding.

Over GMTP-UDP, `reporter_addr` and `reporter_port` in REQUESTNOTIFY have the meaning of Section 8.5 (relay-mediated reporter channel), and `mcst_addr`/`mcst_port` the meaning of Section 8.4.

### 5.4 Validation of an inner packet

A GMTP-UDP receiver MUST apply these checks, in the place given by Section 4.4, before any other processing. They are the checks of `gmtp_check_packet()` plus the version and padding checks that the kernel omits.

| Rule | Discard if |
| --- | --- |
| P1 | inner length < 36 |
| P2 | version is 2 or 3 (0 and 1 are both GMTP v1, Section 5.2) |
| P3 | type > 20 (`GMTP_PKT_INVALID` is 21) |
| P4 | a fixed-header padding bit is 1: octet 0 bit 7, octet 1, octet 3 bits 7..3 (bits 15..11 of the hdrlen word), octet 5 bits 7..6, octets 10..11 |
| P5 | `hdrlen < 36 + variable_len(type)` or `hdrlen > inner length` |
| P6 | REGISTER_REPLY or ROUTE_NOTIFY with `nrelays > 69` or `hdrlen < 38 + 20 x nrelays` |
| P7 | the endpoint does not implement the type (2, 11, 12 and 13 in today's code); checked last, after O5 and A1 |

**Header extension.** If hdrlen is larger than the length that the type and `nrelays` define, the octets in between are a header extension: the receiver MUST ignore them, and the payload starts at octet `hdrlen`. Senders MUST NOT create an extension (Section 5.2). It exists only so that a receiver does not depend on a value that the kernel itself does not use: `gmtp_data()` (`include/linux/gmtp.h:393-396`) computes the payload offset from the type (`36 + variable_len`) and ignores hdrlen and the relay list (note N10). A gateway that forwards such a packet to the native side MUST first remove the extension and set hdrlen exactly.

### 5.5 Future profile (informative)

A later profile (value 2) is expected to use network byte order for every field, no padding, and a checksum, as a GMTP v2 wire format. It is out of scope here; the shim already lets both profiles share a port. See Section 14.

## 6. Use of UDP (normative)

### 6.1 One GMTP connection per UDP flow

A GMTP-UDP client SHOULD use a distinct local UDP port for each GMTP connection, so that different GMTP connections have different UDP 4-tuples, as [RFC6773] Section 3.8 recommends for DCCP-UDP ("SHOULD"). A shared daemon (relayd, a system service) MAY multiplex many GMTP connections over one UDP port; it then relies on the third demultiplexing stage (Section 6.4).

### 6.2 Ports

- A GMTP-UDP **server, relay or gateway** listens on a configured UDP port and advertises it out of band: configuration, a `gmtp+udp://host:port/flowname` URI, or a DNS SRV record (Section 8.2.3). Until IANA assigns a port (Section 12), implementations MUST NOT hard-code a default listening port in released software. The same holds for the RELAYQUERY discovery port (Section 8.2.2).
- For tests and CI only, implementations use the **lab port 61230**. It lies in the Dynamic Ports range 49152-65535 [RFC6335], which RFC 6335 Section 8.1.2 says "MUST NOT be used as a service identifier"; that is why it is a lab constant and not a default. It is outside the default Linux ephemeral range (32768-60999, `ip_local_port_range` [LINUX-SYSCTL]) but inside the Windows dynamic range (49152-65535 [MS-PORTS]), so a Windows CI runner can occasionally find it in use; tests SHOULD fall back to an ephemeral port and pass it to the peer.
- A **client** uses an ephemeral local port.
- The GMTP `sport` and `dport` inside the inner header keep their native meaning (they identify the GMTP connection and, for a server, the media service). They are independent of the UDP ports, as the DCCP ports are in DCCP-UDP. Relays rewrite them only where Sections 8.4 and 8.5 say so.

### 6.3 Checksums

#### 6.3.1 UDP checksum

A sender MUST compute the UDP checksum [RFC768] over IPv4 and over IPv6, and MUST NOT send a zero UDP checksum. The zero-checksum mode that [RFC6935] and [RFC6936] allow for some IPv6 tunnels MUST NOT be used. On IPv6 the stack already drops a datagram with a zero checksum ([RFC8200] Section 8.1). On IPv4, a receiver that can see the UDP checksum field (a kernel implementation, or a gateway or relay that receives on raw sockets) MUST discard a GMTP-UDP datagram whose UDP checksum is zero, as DCCP-UDP does ([RFC6773] Section 3.3). Ordinary user-space UDP sockets on Linux, Windows, Apple and Android platforms deliver such a datagram without telling the application; those receivers cannot apply the check and rely on the mandatory Shim Checksum (Section 6.3.2), which gives every receiver an integrity check that does not depend on the platform.

#### 6.3.2 Shim Checksum (mandatory, end to end)

The UDP checksum is recomputed (or incrementally updated) by every NAT, relay and gateway, and a user-space receiver cannot tell whether it was present. The Shim Checksum covers the shim and the inner packet end to end, and does not cover IP addresses or UDP ports, so NATs do not change it.

- The Shim Checksum is the 16-bit one's complement of the one's complement sum [RFC1071] of the whole UDP payload (shim with the checksum field set to 0, options, inner packet or probe body), padded with one zero octet if its length is odd. If the result is 0x0000 it is sent as 0xFFFF.
- A sender MUST set C=1 and compute the Shim Checksum on every datagram, DATA included (Section 4.2). A receiver MUST verify it (rule S8) and MUST discard a datagram with C=0 (rule S7). The cost is one pass over each datagram in user space; this resolves open question Q2 of draft 1.
- A relay or gateway that forwards an inner packet MUST recompute the Shim Checksum if it changed any octet of the UDP payload (an option added or removed, a port rewritten under Sections 8.4 or 8.5, an address rewritten under Section 9.3, the version normalized under Section 9.2). The checksum then only covers the path from that relay on. A relay MAY update it incrementally.

#### 6.3.3 Inner GMTP checksum

GMTP v1 has no checksum field (Section 5.1). Profile 1 does not add one. Native GMTP over IP protocol 100 therefore has no transport-layer integrity check; see Section 14, note N2.

### 6.4 Demultiplexing

1. **Stage 1, UDP.** The datagram arrives on a UDP socket selected by the operating system from the UDP 4-tuple.
2. **Stage 2, shim.** Section 4.4: the GMTP-aware demultiplexer (step 0), then magic, version, checksum, options, inner validation.
3. **Stage 3, GMTP connection.**
   - A unicast inner packet is matched to a connection by the GMTP-UDP 6-tuple <remote IP, remote UDP port, remote GMTP port (`sport`), local IP, local UDP port, local GMTP port (`dport`)>. This is the DCCP-UDP rule ([RFC6773] Section 3.8): two clients behind different NAPTs can pick the same GMTP port, so the UDP ports MUST be part of the key. DATA on the unicast tree matches this way because the relay rewrites its ports (Section 8.4); the receiver MUST also check that `flowname` equals the flowname of the connection and discard the packet otherwise.
   - A packet received on a UDP multicast channel (Section 8.4) is matched by <`flowname`, multicast group, UDP destination port>, as the kernel matches `PACKET_MULTICAST` packets by flowname in `gmtp_v4_rcv()` (`gmtp/host/net/gmtp/ipv4.c`).
   - A packet with a CHANNEL option is a reporter-channel packet (Section 8.5): at a relay it is matched by its handle; at a client or reporter by the 6-tuple of the reporter-channel connection.
4. **No match.** A REQUEST, REGISTER or RELAYQUERY that matches no connection starts the corresponding procedure of Section 8, subject to the address-validation rules of Section 7.3. Any other unmatched packet MUST be discarded; an endpoint MAY answer with RESET (`GMTP_RESET_CODE_NO_CONNECTION`) only to an address it has already validated.
5. **Rebinding.** A packet that matches a connection on everything except the remote IP or remote UDP port is handled by Section 7.4.

### 6.5 MTU, fragmentation and PMTU

- **No fragmentation.** Over IPv4 a sender MUST set the DF bit on GMTP-UDP datagrams (for example `IP_PMTUDISC_PROBE` or `IP_PMTUDISC_DO` on Linux, `IP_DONTFRAGMENT` on Windows). Over IPv6 a sender MUST NOT use the Fragment header for GMTP-UDP. A receiver MAY accept datagrams that the network reassembled.
- **Packetization-layer PMTU.** A sender MUST use DPLPMTUD [RFC8899] with the KEEPALIVE probe and probe-ack of Section 7.2, and MAY also use PTB messages ([RFC1191] for IPv4, [RFC8201] for IPv6) validated as in [RFC8899] Section 4.6.1 and Section 6.7. In this document PLPMTU is the UDP payload size (shim + inner packet).
- **Base size.** BASE_PLPMTU is 1200 octets of UDP payload. [RFC8899] Section 5.1.2 recommends 1200 explicitly for IPv4 and notes that a suitable BASE_PLPMTU is usually larger; for IPv6 it is derived from the 1280-octet minimum link MTU (1280 - 40 - 8 = 1232). GMTP-UDP uses 1200 on both, which is also the minimum QUIC requires ([RFC9000] Section 14). Before the path is validated a sender MUST NOT send a GMTP-UDP datagram larger than 1200 octets of UDP payload. An endpoint MUST NOT use GMTP-UDP on a path that cannot carry 1200 octets.
- **Maximum media payload.** The usable media payload of a DATA packet is `PLPMTU - Shim Len x 4 - 40` (36-octet fixed header plus the 4-octet DATA part). With no shim options this is:

| Path | IPv4 (MTU 1500) | IPv6 (MTU 1500) | Base, before PLPMTUD |
| --- | --- | --- | --- |
| UDP payload (PLPMTU) | 1472 | 1452 | 1200 |
| Media payload of DATA | 1424 | 1404 | 1152 |
| Native GMTP, for comparison (`gmtp_sync_mss()`: PMTU - IP - 36) | 1444 (DATA part not subtracted, see N5) | n/a (IPv4 only today) | |

- **Relay lists.** A REGISTER_REPLY or ROUTE_NOTIFY with `nrelays` entries, `k` of which are IPv6 (Section 10.2), and no other options needs `8 + 38 + 20 x nrelays + 20 x k` octets of UDP payload (other options add their length plus padding). Because Shim Len is at most 255 words, at most 50 ADDR6 options fit in one shim ((1020 - 8) / 20). Limits:

| Relay list | 1200 (base) | 1452 (IPv6, MTU 1500) | 1472 (IPv4, MTU 1500) |
| --- | --- | --- | --- |
| All IPv4 (`k = 0`): `46 + 20n` | 57 | 70 -> 69 (`GMTP_MAX_RELAY_NUM`) | 71 -> 69 |
| All IPv6 (`k = n`): `46 + 40n` | 28 | 35 | 35 |

- **Appending to a relay list.** The native kernel appends a relay entry to REGISTER_REPLY and ROUTE_NOTIFY in transit: `gmtp_add_relayid()` (`gmtp/host/net/gmtp/proto.c:463-494`, called from `gmtp/common/net/gmtp/gmtp-inter/input-inter.c:280` and `:453`, and from `gmtp/common/net/gmtp/input.c:465`) puts a 20-octet entry with its own `relay_id` and `relay_ip = gmtp_dev_ip(skb->dev)` at the end of the list, increments `nrelays`, adds 20 to hdrlen, and refuses when `nrelays >= 69`. It has no PMTU check. A GMTP-UDP relay appends in the same way and at the same place (its own reachable address in `relay_ip`, or 0.0.0.0 plus ADDR6 field id 4 with Index equal to its position), and MUST NOT append when `nrelays >= 69` or when the result would exceed the PLPMTU towards the next hop; it then forwards the list unchanged and MUST log it. A gateway that receives a native list that does not fit in the PLPMTU of the UDP side (with ORIGIN and any ADDR6 options) MUST replace the list by a single entry for itself (`nrelays` = 1, hdrlen adjusted) and MUST log it; the gateway then relays the traffic for the relays it removed (Section 9.3).
- **Socket option.** `GMTP_SOCKOPT_GET_CUR_MSS` in libgmtp returns the current maximum media payload of a DATA packet.

### 6.6 Congestion control

GMTP-UDP carries the GMTP congestion control unchanged: GMTP-MCC (TFRC-based, [RFC5348]-style, see `gmtp/common/net/gmtp/mcc/`) towards reporters and GMTP-UCC at relays. This satisfies the congestion-control requirement of the UDP usage guidelines ([RFC8085] Section 3.1). Control messages (Section 7) are not congestion controlled and MUST be rate limited as stated there.

### 6.7 ICMP

GMTP-UDP follows the ICMP rules of DCCP-UDP ([RFC6773] Section 3.6) and the UDP usage guidelines ([RFC8085] Section 5.2):

- An endpoint that receives ICMP or ICMPv6 messages for its UDP socket (for example through `IP_RECVERR` on Linux) MUST validate each message before acting on it: the quoted packet MUST match the UDP 4-tuple of an active GMTP-UDP connection and, where the quote is long enough, the shim magic and the GMTP ports of that connection. Messages that do not match MUST be ignored. [RFC5927] describes the attacks this prevents.
- Destination Unreachable (port, host, network, administratively prohibited) and Time Exceeded are soft errors for a connection in the `GMTP_OPEN` state: they MUST NOT close it; the connection ends by its own idle timeout (Section 7.2) or by CLOSE/RESET. For a connection that has not received any packet yet (`GMTP_REQUESTING`, or a REGISTER waiting for its reply) the endpoint MAY abort the attempt after a validated port or host unreachable and try the next relay or method of Section 8.2.
- Packet Too Big (IPv6) and Fragmentation Needed (IPv4) are handled by Section 6.5, validated as in [RFC8899] Section 4.6.1.
- An endpoint MUST NOT rely on receiving ICMP: many paths and many user-space platforms do not deliver it. ICMP processing SHOULD be rate limited.

## 7. NAT traversal, keepalive and rebinding (normative)

### 7.1 Who opens the NAT

GMTP-UDP assumes the common case where the client (and possibly a relay) is behind a NAT and the server or the relay it talks to has a reachable UDP endpoint. The client's first REQUEST (or a relay's REGISTER) creates the NAT mapping. Every later packet to the client MUST be sent from the UDP endpoint that received the REQUEST to the source UDP endpoint of the REQUEST as seen by the receiver. Clients never send to each other directly: client-to-reporter traffic goes through the relay (Section 8.5). An endpoint behind a NAT that must accept connections (a server or relay in a home network) needs a port mapping configured out of band (manual, PCP, UPnP); this document does not define hole punching.

### 7.2 Keepalives and probes

NAT UDP mappings expire after two minutes or more on compliant NATs ([RFC4787] REQ-5), and often sooner in practice ([RFC8085] Section 3.5). In GMTP the upstream direction can be silent for a long time: an ordinary client that is not a reporter sends no ACK or FEEDBACK while it receives DATA.

- An endpoint that has sent nothing on a UDP 4-tuple for one keepalive interval while it expects to keep receiving on it MUST send a control message with a KEEPALIVE option, Kind 0. The base `KEEPALIVE_INTERVAL` defaults to 25 s, MUST be configurable, and MUST NOT be configured below 15 s. The sender SHOULD randomize each interval, and the randomized interval MUST NOT be below 15 s: each interval is `max(15 s, KEEPALIVE_INTERVAL x U)` with `U` uniform in [0.8, 1.2]. This keeps keepalives at most once every 15 seconds ([RFC8085] Section 3.5).
- A Kind 0 keepalive does not get an answer.
- A **probe** is Kind 1. It is used for DPLPMTUD (Section 6.5), for address validation (Section 7.3) and for path validation (Section 7.4). Its Size field is the total UDP payload size of the probe; the sender pads the datagram to that size with a zero probe body after the shim.
- A **probe-ack** is Kind 2. The receiver of a probe answers with one probe-ack with the same Nonce and Size and no probe body. If the probe carried a COOKIE option, the probe-ack MUST carry the same COOKIE unchanged. A probe-ack MUST NOT be larger than the probe it answers. An endpoint MUST NOT send more than one probe-ack per received probe.
- An endpoint SHOULD limit control messages to a peer to 10 per second.
- To an address that it has not validated (Section 7.3), an endpoint MUST NOT send any control message except (a) a probe-ack that answers a probe from that address, and (b) a probe that carries a COOKIE option for address or path validation (Sections 7.3 and 7.4), within the three-times budget of Section 7.3. A DPLPMTUD probe larger than the budget allows MUST wait until the address is validated.
- A connection with no datagram received for `IDLE_TIMEOUT` (default 3 x `KEEPALIVE_INTERVAL`) is closed silently.

### 7.3 Address validation and anti-amplification

A REQUEST is at least 44 octets of UDP payload (8-octet shim plus the 36-octet header; 64 octets with PATH_TOKEN and TARGET, as REQUEST-b in Section 13), and it can start a media stream of megabits per second. With a spoofed source address it would turn a relay or server into a reflector. GMTP-UDP therefore uses the rule of QUIC ([RFC9000] Section 8.1):

- An endpoint that receives a REQUEST, REGISTER or RELAYQUERY from a UDP endpoint it has not validated MUST NOT send to that endpoint more than three times the number of UDP payload octets it has received from it, until the address is validated. Every datagram counts: replies, probes and probe-acks.
- To validate it, the endpoint includes a COOKIE option in its first reply (REQUESTNOTIFY, REGISTER_REPLY, RELAYQUERY_REPLY) or sends a Kind 1 probe with a COOKIE, within that budget (Section 7.2). The cookie MUST be unpredictable to an off-path attacker (for example an HMAC of the peer's UDP 4-tuple and a time slot under a local secret, [RFC4086] for the randomness).
- The peer MUST echo the COOKIE option unchanged: in the probe-ack if the cookie came in a probe (Section 7.2), otherwise in its next datagram to that endpoint (an ACK, a keepalive, or any other packet). The address is validated when a datagram with a correct cookie arrives from it.
- DATA MUST NOT be sent to an unvalidated address beyond the three-times budget.
- Example: a 44-octet REQUEST allows 132 octets back; a REQUESTNOTIFY with a COOKIE is 8 + 12 (COOKIE and padding) + 72 = 92 octets and fits.

### 7.4 Rebinding and path token

A NAT can change the client's public address or port during a connection (NAT rebinding). The GMTP v1 header carries no connection identifier other than the ports and the flowname, which an attacker can see or guess, so GMTP-UDP adds an optional path token.

- A connection initiator (client, or a relay registering upstream) SHOULD choose a random 8-octet PATH_TOKEN when it opens the connection and include the PATH_TOKEN option in **every** datagram it sends on that connection (REQUEST or REGISTER, ACK, FEEDBACK, DATAACK, reporter-channel packets, keepalives). Downstream packets (DATA from server or relay) do not carry it.
- The responder stores the token with the connection.
- When a datagram matches a connection on everything except the remote IP address or UDP port: if the connection has a token and the datagram carries the same token, the responder MUST validate the new path ([RFC9000] Section 8.2): it sends a Kind 1 probe with a fresh nonce and a COOKIE to the new UDP endpoint, within the three-times budget that the datagrams received from the new endpoint give (Section 7.3), and it MUST switch the connection to the new endpoint only after it receives from that endpoint the probe-ack with the same nonce and the same COOKIE. Until then it keeps sending to the old endpoint. If the connection has no token, or the token differs, the datagram MUST be treated as unmatched (Section 6.4, item 4).
- After the switch the responder restarts DPLPMTUD on the new path from BASE_PLPMTU.
- The token is not a security credential against an on-path attacker; Section 11.

## 8. Mapping GMTP functions onto UDP (normative)

### 8.1 Connection setup and teardown

The GMTP state machine is unchanged. REQUEST, REGISTER, REGISTER_REPLY, REQUESTNOTIFY, ROUTE_NOTIFY, DATA, ACK, FEEDBACK, ELECT_*, DELEGATE*, CLOSE and RESET are carried as Profile 1 inner packets with the same field semantics as in native GMTP, except where Sections 8.4 and 8.5 change the ports or the meaning of the reporter fields. Retransmission timers, sequence numbers (`iss`, `gss`, `gsr`) and rate fields are unchanged.

Where native GMTP reads an address from the IP header, GMTP-UDP reads the remote UDP endpoint instead:

| Native source of the value | GMTP-UDP replacement |
| --- | --- |
| `iph->saddr` of the received packet (for example `relay_ip = ip_hdr(rcv_skb)->saddr` in `gmtp_make_delegate()`, the self-promoted `relay_id` in `gmtp_v4_promote_request()`) | remote IP address of the UDP datagram (after NAT) |
| `gh->sport` used as the relay's port in DELEGATE (`relay_port = rxgh->sport`) | unchanged (GMTP port); the relay's UDP port is the source UDP port of the datagram, or the port in TARGET |
| destination IP of a REQUEST (the server) | the TARGET option, if the REQUEST went to a relay (8.2.1); otherwise the destination of the datagram |
| `reporter_addr`/`reporter_port` of REQUESTNOTIFY (`gmtp_sock_connect()` to the reporter in `input.c:401-418`) | the relay's UDP endpoint and a reporter handle (Section 8.5) |

### 8.2 Relay discovery

Native discovery relies on a first-hop relay intercepting a REQUEST sent with TTL 1; when the Request is retransmitted a fourth time the client promotes itself to relay and sends REGISTER to the server (`hook_func_gmtp_out()` and `gmtp_v4_promote_request()` in `gmtp/host/net/gmtp/ipv4.c`). Routers do not intercept UDP, so GMTP-UDP uses the following methods, in this order of preference. An implementation MUST support 8.2.1 and 8.2.4, and MAY support 8.2.2 and 8.2.3.

#### 8.2.1 Configured relay (REQUIRED)

The client is configured with a relay's UDP endpoint. It sends its REQUEST to that endpoint with a TARGET option that names the server's UDP endpoint, and `dport` set to the server's GMTP port, exactly as in a native REQUEST. The relay processes it as `gmtp_inter_request_rcv()` does for an intercepted REQUEST: it answers the client with REQUESTNOTIFY and, if it does not yet carry the flow, sends REGISTER to the server's UDP endpoint from TARGET (or to its own upstream relay, relay to relay, with its own TARGET). A relay MUST apply an allow list or authentication before acting on TARGET and MUST NOT contact a TARGET that its policy does not allow (open-relay abuse, Section 11).

#### 8.2.2 Local discovery with RELAYQUERY (OPTIONAL)

Packet types 6 and 7 exist in the type enum but are never sent by the current code. GMTP-UDP gives them this meaning:

- A client sends RELAYQUERY (type 6, header only, `flowname` set to the wanted flow, `dport` the server's GMTP port) to the discovery group on the **discovery port**. The discovery port MUST be configured by the deployment; there is no default (Section 6.2), and tests use the lab port. The group is IPv4 `239.255.71.77` (IPv4 Local Scope 239.255.0.0/16, [RFC2365] Section 6.1) with TTL 1, or an IPv6 link-local transient group under `ff12::/16` configured by the deployment (flag T=1, scope 2, [RFC4291] Section 2.7). These group addresses are deployment-local; this document does not ask IANA for a group.
- A relay that accepts clients for that flow answers by unicast with RELAYQUERY_REPLY (type 7, header only, `hdrlen` 36) whose **payload** is one 20-octet relay entry (`relay_id`, `relay_ip`); if the relay's address is IPv6, `relay_ip` is 0 and an ADDR6 option with field id 5 carries it. The relay's UDP port is the source port of the reply. The reply counts against the three-times budget of Section 7.3.
- The client then proceeds as in 8.2.1 with the relay that answered first.

#### 8.2.3 DNS SRV (OPTIONAL, after service-name registration)

A deployment MAY publish `_gmtp._udp.<domain>` SRV records [RFC2782] for relays and servers. The service name "gmtp" is not registered yet (checked in the IANA registry on 2 Dec 2026); Section 12 gives the plan. Until then this method MUST NOT be enabled by default.

#### 8.2.4 Direct to server and self-promotion (REQUIRED)

With no relay configured or found, the client sends REQUEST to the server's UDP endpoint. If three retransmissions of the REQUEST get no REQUESTNOTIFY, it promotes itself to relay on the next attempt and sends REGISTER directly to the server, as native GMTP does. In GMTP-UDP the promoted client MUST use a random 16-octet `relay_id` (not its IP address and port, which collide across NATs: many clients are 192.168.x.y behind different NATs).

### 8.3 Relay to relay and route notification

A relay that registers upstream is a GMTP-UDP initiator towards the next relay or the server, with its own UDP socket, PATH_TOKEN and TARGET. REGISTER_REPLY and ROUTE_NOTIFY carry the relay list; each relay appends itself as Section 6.5 says, which is what the native `gmtp_add_relayid()` does. DELEGATE and DELEGATE_REPLY are unicast on the UDP 4-tuple of the connection they concern. `relay_ip` names the new relay's address reachable from the receiver (or 0.0.0.0 plus ADDR6 field id 1) and `relay_port` its GMTP port, as native (`gmtp_make_delegate()`). DELEGATE has no field for the new relay's UDP port; until a later revision adds one (Section 14, Q4), the relays of one deployment MUST listen for GMTP-UDP on the same configured UDP port, and the receiver of a DELEGATE uses that port. Reporter election uses the channel of Section 8.5. Deployments on untrusted networks SHOULD configure which relay identities a client accepts (Section 11).

### 8.4 Media delivery: unicast tree and optional UDP multicast

Native relays put each flow on an IPv4 multicast channel taken from 239.192.0.0/14 (`get_mcst_v4_addr()` in `gmtp/common/net/gmtp/gmtp-inter/gmtp-inter.c`, Organization Local Scope, [RFC2365] Section 6.2) and announce it in REQUESTNOTIFY (`mcst_addr`, `mcst_port`). Native clients match channel DATA by flowname (`PACKET_MULTICAST` in `gmtp_v4_rcv()`).

- **Default: unicast tree.** A GMTP-UDP relay sends a copy of each DATA packet to each client's UDP endpoint. It announces this with `mcst_addr` = 0.0.0.0 and `mcst_port` = 0 in REQUESTNOTIFY. In each copy the relay MUST set `sport` to the GMTP port to which the client sent its REQUEST (the `dport` of the REQUEST, normally the server's GMTP port) and `dport` to the client's GMTP port (the `sport` of the REQUEST), keep `flowname` and every other field, and recompute the Shim Checksum. The client receives the copy on the socket that sent the REQUEST and matches it by the 6-tuple and the flowname (Section 6.4). Relays chain the same way (a relay is a client of its upstream relay). A gateway that sends native DATA to UDP clients applies the same rewriting (Section 9.2). This works through NAT and needs no multicast routing.
- **Optional: UDP multicast.** Inside an administrative domain that routes multicast, a relay MAY announce a channel: IPv4 from 239.192.0.0/14 as today, or an IPv6 organization-local transient group under `ff18::/16` (flag T=1, scope 8, [RFC4291] Section 2.7; a unicast-prefix-based group under `ff38::/16` also works) carried in ADDR6 field id 2. In GMTP-UDP, `mcst_port` is the **UDP** destination port of the channel; the relay chooses it (it MUST be at least 1024 and need not equal the server's GMTP port) and also writes it into the `dport` of the DATA packets it sends to the channel. Clients join the group (IGMP/MLD), bind that UDP port with address reuse enabled, and match by flowname, group and port (Section 6.4).
- **Unicast fallback.** A client that cannot join the announced group MUST send a new REQUEST for the same flow with the UNICAST option. A relay that receives a REQUEST with UNICAST MUST serve that client on the unicast tree and answer with a REQUESTNOTIFY with `mcst_addr` 0.0.0.0 and `mcst_port` 0; a relay that serves only the unicast tree ignores the option. A client MAY send UNICAST in its first REQUEST when it knows it cannot receive multicast.
- Upstream packets (ACK, FEEDBACK, DATAACK, keepalives) always go by unicast to the relay's UDP endpoint; client-to-reporter packets go there too and the relay forwards them (Section 8.5).

### 8.5 Reporter channel (relay-mediated)

In native GMTP a relay elects some clients as reporters and announces the reporter of a client in REQUESTNOTIFY (`reporter_addr`, `reporter_port`); the client opens a socket to that address (`gmtp_sock_connect(sk, GMTP_SOCK_TYPE_REPORTER, …)`) and sends ELECT_REQUEST, then ACKs, to the reporter, which is another client (`gmtp/common/net/gmtp/input.c:401-418`). Over UDP the reporter is usually behind a NAT and `reporter_port` is a GMTP port, not a UDP port, so GMTP-UDP routes this traffic through the relay, which both clients already reach:

1. **Announcement.** In REQUESTNOTIFY sent over GMTP-UDP, the relay MUST set `reporter_addr` to 0.0.0.0 and `reporter_port` to a **reporter handle** `H_r`: a non-zero 16-bit value, unique at the relay, that it maps to the reporter's connection (the reporter's UDP 4-tuple and GMTP port). A client that receives a REQUESTNOTIFY over GMTP-UDP MUST treat `reporter_port` as a handle at the relay's UDP endpoint and MUST ignore `reporter_addr`. ADDR6 field id 3 (`reporter_addr`) is therefore reserved and never sent (Section 10.2).
2. **Client to relay.** The client sends its reporter-channel packets (ELECT_REQUEST, then ACK, CLOSE and RESET on that channel) to the relay's UDP endpoint with `dport` = `H_r` and a CHANNEL option whose handle is `H_r`. `sport` is the client's GMTP port for the reporter socket.
3. **Relay to reporter.** The relay looks up `H_r`, allocates (once per client and reporter) a **client handle** `H_c` that maps to the client's UDP 4-tuple and GMTP port, rewrites `sport` to `H_c`, `dport` to the reporter's GMTP port and the CHANNEL handle to `H_c`, recomputes the Shim Checksum, and sends the packet on the reporter's UDP 4-tuple.
4. **Reporter to client.** The reporter answers (ELECT_RESPONSE, and ACK, CLOSE, RESET as native) to the relay's UDP endpoint with `dport` = `H_c` and CHANNEL `H_c`. The relay maps it back: `sport` = `H_r`, `dport` = the client's GMTP port, CHANNEL `H_r`, checksum recomputed, sent on the client's UDP 4-tuple.
5. **Rules.** The CHANNEL handle MUST equal the relay-side port of the hop (`dport` towards the relay, `sport` from the relay); rule O5 discards a mismatch. A relay MUST discard a CHANNEL packet whose handle it did not allocate or that does not come from the UDP 4-tuple the handle belongs to. A relay forwards a reporter-channel packet only between validated addresses (Section 7.3); the forwarded packet has the same size as the received one, so the channel adds no amplification, and the relay MAY rate limit it. Handles expire with the connections they map. A packet to a handle without a CHANNEL option does not match the channel and is processed as an ordinary packet to the relay.

The relay-side GMTP state (election, reporter list) is unchanged; only the transport path of the client-reporter messages changes. Packets between a reporter and its relay (FEEDBACK, ACK to the relay) do not use the channel.

### 8.6 CLOSE and RESET

CLOSE and RESET are carried unchanged (with CHANNEL on the reporter channel, Section 8.5). A RESET sent to a GMTP-UDP peer MUST go to a validated address (Section 7.3). After CLOSE, an endpoint SHOULD keep the GMTP-UDP 6-tuple for `GMTP_TIMEWAIT_LEN` (60 s in `gmtp.h`) to absorb late packets, and MUST then forget the path token and cookie state.

## 9. Interoperation with native GMTP on IP protocol 100 (and 254) (normative)

This section is what the gateway mode of relayd (#65) implements.

### 9.1 Model

A gateway has a native side (raw IP protocol 100 socket or the kernel module) and a GMTP-UDP side. It is a GMTP relay for both sides: it terminates the flows it is a relay for, or forwards packets where Section 9.3 allows. It keeps a translation table with one entry per GMTP connection:

`{native peer IPv4, GMTP sport, GMTP dport, flowname}  <->  {UDP peer endpoint, path token, cookie state, reporter and client handles}`

### 9.2 Native to UDP

1. Validate the native packet with Section 5.4 (rules P1..P7). Version 0 is valid (Section 5.2).
2. Take the IP payload as the inner packet. If its version is 0, set it to 1 (octet 0, bits 1..0); this is the only change to a packet that needs no other rewriting.
3. Rewrite the address fields listed in 9.3 if needed, apply the port rewriting of the unicast tree (Section 8.4) to DATA and of the reporter channel (Section 8.5) to reporter traffic, and apply the relay-list rule of Section 6.5.
4. Build the shim: K=0, C=1, Inner Profile 1, ORIGIN option (family 4, protocol 100 or 254, native source address), and the CHANNEL option on reporter-channel packets.
5. Compute the Shim Checksum over the result and send to the UDP peer endpoint of the table entry, with the UDP checksum.

The legacy vectors of Section 13 show steps 2, 4 and 5 for each kernel builder that sends version 0.

### 9.3 Address fields that cross realms

Profile 1 embeds IPv4 addresses in REQUESTNOTIFY (`mcst_addr`, `reporter_addr`), DELEGATE and DELEGATE_REPLY (`relay_ip`, `relay_port`), and the relay lists of REGISTER_REPLY and ROUTE_NOTIFY. Native relays on the native side of a gateway append their own IPv4 `relay_ip` entries in transit (`gmtp_add_relayid()`, Section 6.5). An address from one side is often unreachable from the other (private addresses, NAT, IPv6-only UDP clients). When a gateway forwards such a packet and the address is not reachable from the destination side, it MUST replace the address (and port, for DELEGATE) by its own endpoint on the destination side and create the table entry that relays the traffic, like an application-level gateway. In particular:

- the native `reporter_addr`/`reporter_port` become a reporter handle of the gateway (Section 8.5);
- for a multicast channel that UDP clients cannot join, the gateway joins the native channel itself and rewrites REQUESTNOTIFY to `mcst_addr` 0.0.0.0, `mcst_port` 0 (unicast tree, Section 8.4);
- relay-list entries that the UDP side cannot reach are replaced by the gateway's own entry, or the whole list by a single gateway entry when it does not fit (Section 6.5).

A gateway that rewrites a packet MUST recompute the Shim Checksum.

### 9.4 UDP to native

1. Validate the shim and the inner packet (Sections 4.4 and 5.4). Control messages (K=1) are handled locally and never forwarded to the native side.
2. Strip the UDP header and the shim; drop the options after using them (TARGET selects the native server, PATH_TOKEN and COOKIE stay in the table, ADDR6 is applied by rewriting per 9.3, CHANNEL is mapped by the handle table). Remove any header extension (Section 5.4).
3. Send the inner packet as an IPv4 packet with protocol 100 (or 254 when configured, see 9.5) **from the gateway's own address**. The gateway MUST NOT use the ORIGIN address or the UDP peer's address as the IP source (that would be spoofing). TTL 64, as `gmtp_inter_build_register()` uses.
4. A REQUEST from a UDP client towards a native server is sent by the gateway as a native REQUEST from the gateway (the gateway acts as the client's relay); the native TTL-1 interception is not used across a gateway.

### 9.5 Protocol 100 and 254

Native GMTP on protocol 254 and on protocol 100 use the same Profile 1 bytes; they differ only in the IP protocol number, and a native host on one does not receive the other (#59). A gateway MAY bridge 254 and 100 when configured to (for the ns-3 and thesis reproducibility setups); it MUST NOT do so by default, because protocol 254 is for experimentation and testing only and must not be enabled by default in products ([RFC3692] Section 1). On the GMTP-UDP side the protocol number does not exist; the ORIGIN option records it for diagnostics.

## 10. IPv6 (normative)

### 10.1 Transport

GMTP-UDP runs over IPv6 exactly as over IPv4, with the IPv6 rules of Sections 6.3.1 (UDP checksum mandatory, [RFC8200] Section 8.1), 6.5 (no fragmentation, PMTU [RFC8201], base 1200), 6.7 (ICMPv6) and 8.4 (MLD for multicast, transient groups). Implementations SHOULD use dual-stack sockets and MUST store remote addresses in a 16-octet form in connection keys (#63). An IPv4-mapped IPv6 address (`::ffff:a.b.c.d`) from a dual-stack socket MUST be converted to IPv4 before it is written into an IPv4 field or compared with one.

### 10.2 IPv6 addresses in Profile 1 fields

Profile 1 has only 4-octet address fields. When the address to write is IPv6, the sender writes 0.0.0.0 in the field and adds an ADDR6 option (Section 4.3) with:

| Field id | Field | Allowed in types | Index |
| --- | --- | --- | --- |
| 0 | reserved | none | |
| 1 | DELEGATE / DELEGATE_REPLY `relay_ip` | 19, 20 | 0 |
| 2 | REQUESTNOTIFY `mcst_addr` | 1 | 0 |
| 3 | reserved (was REQUESTNOTIFY `reporter_addr`, which is always 0.0.0.0 over GMTP-UDP, Section 8.5): MUST NOT be sent | none | |
| 4 | REGISTER_REPLY / ROUTE_NOTIFY relay list `relay_ip` | 4, 5 | position in the list, 0-based, less than `nrelays` |
| 5 | RELAYQUERY_REPLY payload `relay_ip` | 7 | 0 |
| 6..255 | reserved | none | |

A receiver MUST discard the packet (rule A1) if an ADDR6 option has a reserved field id, a field id not allowed for the packet type, an Index out of range, a (field id, Index) pair already seen in the packet, or names an IPv4 field that is not 0.0.0.0; and for field id 5 if the payload has no 20-octet relay entry. At most 50 ADDR6 options fit in one shim (Section 6.5).

ADDR6 has the skip bit clear: an endpoint that does not implement IPv6 MUST discard a packet that carries it (rule O2 applies when the type is unknown to it), rather than use 0.0.0.0. A gateway towards native GMTP (IPv4 only today) applies Section 9.3 and substitutes its own IPv4 address.

## 11. Security considerations (informative)

GMTP v1 has no authentication or encryption, natively or over UDP. GMTP-UDP does not change that; it limits what UDP adds. This section explains the risks; the requirements that address them are stated in Sections 6 to 8, which it cites.

- **Reflection and amplification.** A spoofed REQUEST could make a relay or server stream media to a victim. Section 7.3 (three-times limit and COOKIE validation) makes this a bounded reflection, as in QUIC. Control messages never grow (probe-ack <= probe), probes to unvalidated addresses stay within the budget (Section 7.2), relays forward reporter-channel packets without growth (Section 8.5), and control messages are rate limited.
- **Off-path injection and hijacking.** Sequence numbers are 32-bit and start from a value derived from `secure_gmtp_sequence_number()` in the kernel; an off-path attacker who learns the flowname and ports could still inject DATA, RESET or CLOSE. The PATH_TOKEN (Section 7.4) stops off-path migration of a connection but does not authenticate packets. ICMP messages are validated against active connections (Section 6.7). On-path attackers can read and change everything.
- **Forged relay control.** REGISTER, ELECT_*, DELEGATE and ROUTE_NOTIFY are unauthenticated; a forged DELEGATE can move clients to an attacker's relay. Section 8.3 recommends restricting which relays a client accepts on untrusted networks. Reporter-channel handles (Section 8.5) are bound to the UDP 4-tuple that owns them, so an off-path host cannot use a guessed handle.
- **Open relay.** TARGET lets a client ask a relay to contact any server; Section 8.2.1 requires an allow list or authentication.
- **Discovery.** RELAYQUERY replies on a local link can be spoofed by any host on that link.
- **Privacy.** The flowname identifies the content and is visible to every on-path observer, as natively.
- **Integrity.** The UDP checksum and the mandatory Shim Checksum (Section 6.3) detect corruption, not tampering.
- **Follow-up: confidentiality and authentication.** A later document should define GMTP-UDP over DTLS 1.3 [RFC9147] for unicast legs (client to relay, relay to relay, relay to server). DTLS records start with octets 20..63 (and the DTLS 1.3 unified header with 0b001xxxxx), so they can share the port with the shim through the GMTP-aware demultiplexer of Section 4.4 (first octet 0x0E is checked before the [RFC9443] ranges). DTLS does not cover the multicast channel; that needs group keying and is out of scope.

## 12. Port and service-name plan (normative for implementations; IANA steps need Leandro's approval)

Facts ([IANA-PORTS], checked 2 Dec 2026): no service name "gmtp" is registered; DCCP-UDP holds UDP 6511 (`dccp-udp`, [RFC6773]) and SCTP-over-UDP holds UDP 9899 (`sctp-tunneling`, [RFC6951]).

**Phase A, now (no IANA action).**
- No default listening port and no default discovery port in released software (Section 6.2). Endpoints are configured or advertised.
- Tests and CI use the lab port 61230 (Section 6.2).
- The `gmtp+udp://host:port/flowname` URI and the configuration of libgmtp and relayd name the port explicitly.

**Phase B, after this spec is merged and Leandro approves the request in his own words.**
1. Prepare the request with the fields of [RFC6335] Section 8.1.1: Service Name `gmtp`; Transport Protocol UDP; Assignee and Contact (Leandro Melo de Sales, with the address he chooses); Description "Global Media Transmission Protocol over UDP"; Reference this document (a stable public URL of the merged version); Port Number: one User Port (1024-49151), with the explanation that RFC 6335 requires for a User Port: relays and gateways must be reachable without out-of-band port advertisement, like DCCP-UDP's 6511 for a system-wide daemon ([RFC6773] Section 3.8), and Dynamic Ports cannot be service identifiers; it must also state that the protocol uses multicast (Section 8.4).
2. Alternative with a lower bar: register only the service name `gmtp` for UDP (no port), which is enough for DNS SRV (Section 8.2.3).
3. Submit through the IANA ports and services form (https://www.iana.org/form/ports-services); the request goes to Expert Review ([RFC6335] Section 8.1.2).
4. When assigned, update Section 6.2 to make the assigned port the default for system-wide daemons (relayd, gateway), keep ephemeral ports for applications, as [RFC6773] Section 3.8 does, and record the registry row in `docs/`. (#59 plans a similar record for protocol 100, `docs/iana-protocol-100.md`; that file is future work and does not exist yet.)

Nobody contacts IANA before step 1 is approved by Leandro.

## 13. Test vectors (informative)

`tests/vectors/gmtp-over-udp/vectors.json` holds **111 vectors** in four classes. Each vector has a `class`, an `expect` (`accept` or `discard`) and, for discards, the `rule` id of Section 4.4 that fires first. Vectors with decoded fields also have `gmtp` (the field values) and `native_ip_payload_hex` (the IP payload of the same packet in native GMTP); every vector has `udp_payload_hex` (shim + inner packet). The top-level `counts` gives the class sizes. Every vector uses C=1 (Section 6.3.2).

| Class | Count | What it covers |
| --- | --- | --- |
| positive | 49 | Two per packet type for all 21 types (variant a: typical values, no options; variant b: edge values and options where they apply: PATH_TOKEN and TARGET on REQUEST-b and REGISTER-b, ORIGIN on DATA-b, ADDR6 on RELAYQUERY_REPLY-b, CHANNEL on ELECT_REQUEST-b; REQUESTNOTIFY-a carries the reporter handle of Section 8.5). The 8 vectors of types 2, 11, 12 and 13 are well-formed but expect `discard` with rule P7, because today's endpoints do not implement those types. Plus 7 control messages: KEEPALIVE-a, KEEPALIVE-b (with PATH_TOKEN), PROBE-a (padded to 1200 octets), PROBE_ACK-a, PROBE-b with a COOKIE and PROBE_ACK-b that echoes it (Sections 7.2 and 7.3), COOKIE_ECHO-a. |
| legacy | 6 | Kernel-emitted legacy packets with **version 0**, one per builder of Section 5.1 item 3: REGISTER_REPLY from `gmtp_make_register_reply()` (no relays, and with one relayed entry), control RESET, ACK and ELECT_RESPONSE (`gmtp_ctl_make_*`), DELEGATE (`gmtp_make_delegate()`). Each also has `gateway_udp_payload_hex`: the same packet after the gateway steps of Section 9.2 (version set to 1, ORIGIN added, checksum recomputed). Both forms are accepted. |
| boundary | 11 | REGISTER_REPLY with 57 relays (fills 1186 of the 1200-octet base), ROUTE_NOTIFY with 69 relays, REQUEST with hdrlen 2047 (header extension, Section 5.4), CLOSE with Shim Len 255, REQUEST with IPv6 TARGET and UNICAST, DATA with IPv6 ORIGIN and an odd length (17-octet payload), ADDR6 with field ids 1, 2 (with an `ff18::` group), 4 (Index 1) and 50 ADDR6 options (the shim maximum), and an ACK on the reporter channel (CHANNEL). Some of them exceed 1200 or 1452 octets on purpose: they test parser limits, not path sizes. |
| negative | 45 | At least one vector for every rule id (S1..S10, O1..O6, P1..P7, A1), named `NEG-<rule>-<what>`, for example a bad magic, C=0, a wrong checksum, K=1 with profile 1, an unknown critical option, a repeated PATH_TOKEN, TARGET family 6 with Length 10, KEEPALIVE in a K=0 packet, CHANNEL not equal to a port, version 2, non-zero padding in octets 0, 1, 3, 5 and 10, hdrlen below the minimum and above the length, 70 relays, ADDR6 field ids 0 and 3, a duplicate ADDR6, and a non-zero IPv4 field under ADDR6. Each mutation keeps every earlier check valid (the checksum is recomputed unless the vector tests S8), so the expected rule is the one that fires. |

- `gen_vectors.c` builds the inner bytes with the **real uapi structs**, assigning fields as `output.c` does (and, for legacy vectors, leaving `version` at 0 as the builders of Section 5.1 do), and refuses to run on a big-endian host. It builds with GCC and clang (`CC=clang`).
- `check_vectors.py` is independent of the structs. It runs the full receive procedure of Section 4.4 (all rule ids, with an endpoint that does not implement types 2, 11, 12 and 13) on every vector and checks `expect` and `rule`; re-encodes every vector that has decoded fields from the byte tables of Sections 5.2 and 5.3 and checks that the result equals the struct bytes and the inner bytes of the datagram; checks the gateway form of each legacy vector; checks coverage (at least two positive vectors per type, at least one negative vector per rule id) and the counts; and flips every single bit of the shim, the first inner octets and the last 8 octets of every accepted vector (29888 mutants) and checks that each one is discarded.
- `regen.sh` builds and runs both; `regen.sh --check` fails if `vectors.json` is out of date. #67 should run `regen.sh --check` in CI and feed `udp_payload_hex` and `native_ip_payload_hex` to the core codec's unit and fuzz tests, using `expect` and `rule`.
- The vectors are synthesized from the uapi structs and the sender code; none was compared with a packet capture from a real kernel or ns-3/DCE run, because no such capture was available when this draft was written. #67 should add at least one capture-derived vector per emitted type.

Annotated examples (hex, from `vectors.json`):

**REQUEST-a** (UDP payload, 44 octets):

```
0e 47 14 02 01 00 5a 8b                      shim: magic 0e47, SVer 1, K=0 C=1, Shim Len 2 words, Profile 1, rsv 0, checksum 0x5a8b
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

**DATA-a** (shim, then inner bytes; `21` = version 1 | type 8 << 2; hdrlen 40; `e8 03 00 00` = tstamp 1000 LE; then 16 media octets):

```
0e4714020100828b 210028004000c03007d000000900000048e8010010171e252c333a41484f565d646b7279 e8030000 474e555c636a71787f868d949ba2a9b0
```

**REQUEST-b** (shim with options):

```
0e 47 14 07 01 00 89 55                      SVer 1, C=1, Shim Len 7 words (28 octets), Profile 1, checksum 0x8955
03 0a de ad be ef 01 23 45 67                PATH_TOKEN deadbeef01234567
04 0a 04 00 ef 2e c0 00 02 01                TARGET IPv4, UDP 61230, 192.0.2.1
01002400ff3f07d0ef320000d4c3b2a104030201f0f7fe050c131a21282f363d444b5259
                                             REQUEST, server_rtt 4095, P=1, R=1, sport 2000, dport 61234
```

**KEEPALIVE-a** (control message, 20 octets):

```
0e 47 1c 05 00 00 8f 43                      SVer 1, K=1, C=1, Shim Len 5, Profile 0, checksum 0x8f43
02 0a 00 00 11 22 33 44 00 00                KEEPALIVE kind 0, nonce 0x11223344, size 0
00 00                                        PAD1 PAD1
```

**LEGACY-REGISTER_REPLY-server** (native bytes from `gmtp_make_register_reply()`, version 0, and the gateway form):

```
native:  10 00 26 00 40 00 07 d0 c0 30 00 00 01 00 ed 5e 48 e8 01 00 <flowname 16> 00 00
         octet 0 = 0x10: version 0, type 4 (REGISTER_REPLY); hdrlen 38; sport 2000; dport 49200; ucc_type 0, nrelays 0
gateway: 0e 47 14 04 01 00 c8 bb             shim, Shim Len 4 words, checksum 0xc8bb
         84 08 04 64 0a 00 00 02             ORIGIN IPv4, protocol 100, 10.0.0.2
         11 00 26 00 ...                     the same inner packet with version set to 1 (0x11)
```

**BOUNDARY-ACK-channel** (reporter channel, client to relay, Section 8.5):

```
0e 47 14 03 01 00 c1 28                      shim, Shim Len 3 words
07 04 c0 94                                  CHANNEL handle 49300 (= dport, the reporter handle H_r)
25 00 28 00 40 00 c0 30 c0 94 ...            ACK (version 1, type 9), sport 49200, dport 49300
```

**NEG-O3-dup-token** (discard, rule O3: PATH_TOKEN twice, checksum valid):

```
0e 47 14 07 01 00 8c 22  03 0a de ad be ef 01 23 45 67  03 0a de ad be ef 01 23 45 67  01 00 24 00 ...
```

## 14. Notes for GMTP-CTO and GMTP-REV, open questions (informative)

Findings from reading the code at `origin/main` 1b37d38 (unchanged up to 82398e5 in the files cited) while writing this spec. Each needs its own issue or a line in an existing one; none blocks GMTP-UDP. All of them come from reading code and compiling the uapi header; no packet capture from a real kernel or ns-3/DCE run was available.

- **N1, byte order (for #61, #67).** Profile 1 is little-endian for `seq`, `transm_r`, timestamps, `hdrlen` and `server_rtt`, and big-endian for ports and addresses, because the kernel assigns host-order values to `__be32` fields. Two kernels of different endianness would not interoperate today. The portable core must encode Profile 1 byte by byte (Section 5.2) and must not use the bit-field structs. Decision for Leandro and CTO: keep Profile 1 as the only format for v1 (recommended, it is what every experiment used) and define network-order Profile 2 later with GMTP v2.
- **N2, no transport checksum on native GMTP.** Native GMTP packets have no integrity check above the link layer (`gmtp_check_packet()` sets `skb->csum` but nothing verifies a checksum). Profile 2 should carry one.
- **N3, `version` is never checked** on receipt. Section 5.4 (rule P2) now checks it for GMTP-UDP, accepting 0 and 1 because of N9.
- **N4, pointer bug in `gmtp_inter_build_register()`** (`gmtp/common/net/gmtp/gmtp-inter/build.c`, line 575 at 1b37d38): `gr = (struct gmtp_hdr_register*) gh + sizeof(struct gmtp_hdr);` advances by 36 x 16 = 576 octets instead of 36, so the `relay_id` is written outside the header (and possibly outside the skb data). It should be `(struct gmtp_hdr_register *)((u8 *)gh + sizeof(struct gmtp_hdr))`, as `gmtp_hdr_register()` does. The function is called from `gmtp/common/net/gmtp/gmtp-inter/ucc.c:76`.
- **N5, MSS ignores the variable part.** `gmtp_sync_mss()` subtracts only the 36-octet fixed header (`FIXME Account variable part of GMTP Header`), so a full-size DATA packet is 4 octets over the PMTU. GMTP-UDP's limit (Section 6.5) subtracts it.
- **N6, relays append to the relay list in transit, with no PMTU check.** `gmtp_add_relayid()` (`gmtp/host/net/gmtp/proto.c:463-494`) appends a 20-octet entry (own `relay_id`, `relay_ip = gmtp_dev_ip(skb->dev)`) to REGISTER_REPLY and ROUTE_NOTIFY, increments `nrelays`, adds 20 to hdrlen, refreshes the IP checksum, and refuses at `nrelays >= GMTP_MAX_RELAY_NUM` (69). Callers: `gmtp/common/net/gmtp/gmtp-inter/input-inter.c:280` and `:453`, and `gmtp/common/net/gmtp/input.c:465` (a client acting as relay, before ROUTE_NOTIFY). It does not check the PMTU, so a long list can exceed it on the native side. Section 6.5 adds the PLPMTU check for GMTP-UDP relays and the list collapse for gateways. (Draft 1 wrongly said no append path existed; GMTP-REV found it.)
- **N7, uapi diagram.** The ASCII diagram in `include/uapi/linux/gmtp.h` shows a 32-octet header; it should be replaced by the table of Section 5.2 when the header moves to `core/` (#61).
- **N8, browser codec disagrees with the kernel wire format (for #115, #67).** `app/web/src/gmtp-wire.mjs` (merged to `main` in PR #122 after this branch was cut) encodes the fixed header as the 32-octet, all-network-order layout of the uapi ASCII diagram and states that it must stay byte-identical to the C core. The kernel actually emits the 36-octet Profile 1 layout of Section 5.2 (little-endian `seq`, `transm_r`, timestamps, `hdrlen` and `server_rtt`; padding at octets 1 and 10..11). A browser node using that codec would not interoperate with a kernel node or with GMTP-UDP Profile 1. Recommended fix: make `gmtp-wire.mjs` encode Profile 1 and test it against `tests/vectors/gmtp-over-udp/vectors.json`; alternatively register its layout as a separate profile, which this document does not do.
- **N9, several kernel builders send `version` 0.** `gmtp_make_register_reply()`, `gmtp_make_register_reply_open()`, `gmtp_make_delegate()`, `gmtp_ctl_make_reset()`, `gmtp_ctl_make_elect_response()` and `gmtp_ctl_make_ack()` (`gmtp/common/net/gmtp/output.c`, lines in Section 5.1) zero the header and never set `version`; `gmtp_make_route_notify()` and the in-place builders of `build.c` copy it from the received packet. Recommended fix: set `gh->version = GMTP_VERSION` in each of these builders (or once in a common send path). GMTP-UDP accepts version 0 meanwhile (Section 5.2) and its gateways normalize it (Section 9.2).
- **N10, `gmtp_data()` ignores hdrlen.** `gmtp_data()` and `gmtp_data_len()` (`include/linux/gmtp.h:393-401`) locate the payload at `36 + variable_len(type)`, not at `hdrlen`. For REGISTER_REPLY and ROUTE_NOTIFY the "payload" therefore starts at the relay list. GMTP-UDP defines the payload at `hdrlen` and requires senders to set hdrlen exactly (Section 5.4), so both agree on every conforming packet.
- **N11, `server_rtt` wraps in some senders.** `TO_U12` saturation is applied only in `gmtp_transmit_skb()` (`output.c:94-95`); `output.c:368` and `build.c:572` assign without it, so values above 4095 wrap modulo 4096. Section 5.2 asks GMTP-UDP senders to saturate.
- **Q1.** Is the lab port 61230 acceptable to CTO for CI, or should CI always use ephemeral ports?
- **Q2 (resolved in draft 2).** The Shim Checksum is now mandatory (C=1 on every datagram, Section 6.3.2), because user-space receivers cannot see a zero UDP checksum.
- **Q3.** Is the unicast tree the right default for relayd (#65), with UDP multicast opt-in per domain?
- **Q4.** DELEGATE has no field for the new relay's UDP port (Section 8.3). Should a later revision add a UDP-port option for DELEGATE and DELEGATE_REPLY, or is "one UDP port per deployment" enough for M0?

## 15. References

Every RFC below was checked on the RFC Editor site (https://www.rfc-editor.org/) on 2 Dec 2026; titles are as published. A reference is normative when a requirement of this document depends on it (for example the QUIC anti-amplification and path-validation rules of [RFC9000] Sections 8.1 and 8.2, the DCCP-UDP rules of [RFC6773], and the demultiplexing ranges of [RFC7983] as updated by [RFC9443]).

### 15.1 Normative

- [RFC768] Postel, J., "User Datagram Protocol", STD 6, RFC 768, August 1980. https://www.rfc-editor.org/rfc/rfc768
- [RFC1071] Braden, R., Borman, D., and C. Partridge, "Computing the Internet checksum", RFC 1071, September 1988. https://www.rfc-editor.org/rfc/rfc1071
- [RFC2119] Bradner, S., "Key words for use in RFCs to Indicate Requirement Levels", BCP 14, RFC 2119, March 1997. https://www.rfc-editor.org/rfc/rfc2119
- [RFC4291] Hinden, R. and S. Deering, "IP Version 6 Addressing Architecture", RFC 4291, February 2006. https://www.rfc-editor.org/rfc/rfc4291
- [RFC4787] Audet, F., Ed., and C. Jennings, "Network Address Translation (NAT) Behavioral Requirements for Unicast UDP", BCP 127, RFC 4787, February 2007. https://www.rfc-editor.org/rfc/rfc4787
- [RFC6335] Cotton, M., Eggert, L., Touch, J., Westerlund, M., and S. Cheshire, "Internet Assigned Numbers Authority (IANA) Procedures for the Management of the Service Name and Transport Protocol Port Number Registry", BCP 165, RFC 6335, August 2011. https://www.rfc-editor.org/rfc/rfc6335
- [RFC6773] Phelan, T., Fairhurst, G., and C. Perkins, "DCCP-UDP: A Datagram Congestion Control Protocol UDP Encapsulation for NAT Traversal", RFC 6773, November 2012. https://www.rfc-editor.org/rfc/rfc6773
- [RFC7983] Petit-Huguenin, M. and G. Salgueiro, "Multiplexing Scheme Updates for Secure Real-time Transport Protocol (SRTP) Extension for Datagram Transport Layer Security (DTLS)", RFC 7983, September 2016. https://www.rfc-editor.org/rfc/rfc7983
- [RFC8085] Eggert, L., Fairhurst, G., and G. Shepherd, "UDP Usage Guidelines", BCP 145, RFC 8085, March 2017. https://www.rfc-editor.org/rfc/rfc8085
- [RFC8174] Leiba, B., "Ambiguity of Uppercase vs Lowercase in RFC 2119 Key Words", BCP 14, RFC 8174, May 2017. https://www.rfc-editor.org/rfc/rfc8174
- [RFC8200] Deering, S. and R. Hinden, "Internet Protocol, Version 6 (IPv6) Specification", STD 86, RFC 8200, July 2017. https://www.rfc-editor.org/rfc/rfc8200
- [RFC8899] Fairhurst, G., Jones, T., Tüxen, M., Rüngeler, I., and T. Völker, "Packetization Layer Path MTU Discovery for Datagram Transports", RFC 8899, September 2020. https://www.rfc-editor.org/rfc/rfc8899
- [RFC9000] Iyengar, J., Ed., and M. Thomson, Ed., "QUIC: A UDP-Based Multiplexed and Secure Transport", RFC 9000, May 2021. https://www.rfc-editor.org/rfc/rfc9000
- [RFC9443] Aboba, B., Salgueiro, G., and C. Perkins, "Multiplexing Scheme Updates for QUIC", RFC 9443, July 2023. https://www.rfc-editor.org/rfc/rfc9443

### 15.2 Informative

- [RFC1191] Mogul, J. and S. Deering, "Path MTU discovery", RFC 1191, November 1990. https://www.rfc-editor.org/rfc/rfc1191
- [RFC2365] Meyer, D., "Administratively Scoped IP Multicast", BCP 23, RFC 2365, July 1998. https://www.rfc-editor.org/rfc/rfc2365
- [RFC2782] Gulbrandsen, A., Vixie, P., and L. Esibov, "A DNS RR for specifying the location of services (DNS SRV)", RFC 2782, February 2000. https://www.rfc-editor.org/rfc/rfc2782
- [RFC3692] Narten, T., "Assigning Experimental and Testing Numbers Considered Useful", BCP 82, RFC 3692, January 2004. https://www.rfc-editor.org/rfc/rfc3692
- [RFC4086] Eastlake 3rd, D., Schiller, J., and S. Crocker, "Randomness Requirements for Security", BCP 106, RFC 4086, June 2005. https://www.rfc-editor.org/rfc/rfc4086
- [RFC4340] Kohler, E., Handley, M., and S. Floyd, "Datagram Congestion Control Protocol (DCCP)", RFC 4340, April 2006. https://www.rfc-editor.org/rfc/rfc4340
- [RFC5348] Floyd, S., Handley, M., Padhye, J., and J. Widmer, "TCP Friendly Rate Control (TFRC): Protocol Specification", RFC 5348, September 2008. https://www.rfc-editor.org/rfc/rfc5348
- [RFC5927] Gont, F., "ICMP Attacks against TCP", RFC 5927, July 2010. https://www.rfc-editor.org/rfc/rfc5927
- [RFC6935] Eubanks, M., Chimento, P., and M. Westerlund, "IPv6 and UDP Checksums for Tunneled Packets", RFC 6935, May 2013. https://www.rfc-editor.org/rfc/rfc6935
- [RFC6936] Fairhurst, G. and M. Westerlund, "Applicability Statement for the Use of IPv6 UDP Datagrams with Zero Checksums", RFC 6936, May 2013. https://www.rfc-editor.org/rfc/rfc6936
- [RFC6951] Tuexen, M. and R. Stewart, "UDP Encapsulation of Stream Control Transmission Protocol (SCTP) Packets for End-Host to End-Host Communication", RFC 6951, May 2013. https://www.rfc-editor.org/rfc/rfc6951
- [RFC8201] McCann, J., Deering, S., Mogul, J., and R. Hinden, Ed., "Path MTU Discovery for IP version 6", STD 87, RFC 8201, July 2017. https://www.rfc-editor.org/rfc/rfc8201
- [RFC8489] Petit-Huguenin, M., Salgueiro, G., Rosenberg, J., Wing, D., Mahy, R., and P. Matthews, "Session Traversal Utilities for NAT (STUN)", RFC 8489, February 2020. https://www.rfc-editor.org/rfc/rfc8489
- [RFC9147] Rescorla, E., Tschofenig, H., and N. Modadugu, "The Datagram Transport Layer Security (DTLS) Protocol Version 1.3", RFC 9147, April 2022. https://www.rfc-editor.org/rfc/rfc9147
- [IANA-PORTS] IANA, "Service Name and Transport Protocol Port Number Registry". https://www.iana.org/assignments/service-names-port-numbers/service-names-port-numbers.xhtml
- [IANA-PROTO] IANA, "Assigned Internet Protocol Numbers". https://www.iana.org/assignments/protocol-numbers/protocol-numbers.xhtml
- [LINUX-SYSCTL] The Linux kernel documentation, "IP Sysctl" (`ip_local_port_range`). https://docs.kernel.org/networking/ip-sysctl.html
- [MS-PORTS] Microsoft, "The default dynamic port range for TCP/IP has changed since Windows Vista and in Windows Server 2008". https://learn.microsoft.com/en-us/troubleshoot/windows-server/networking/default-dynamic-port-range-tcpip-chang
