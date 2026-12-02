#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Extract GMTP golden vectors from pcap captures of the Linux kernel.

Usage: extract-vectors.py OUTDIR PCAP [PCAP ...]

Writes one OUTDIR/<nn>-<type>.hex file per GMTP packet type found (first
occurrence across the given captures, in order). Each file holds:

  # comment lines: source capture, frame number, original sizes
  # expect: key=value ... fields decoded by this script (independent of the
  #         C codec under test)
  ip: the IPv4 header bytes (hex)
  gmtp: the GMTP header plus at most 16 payload bytes (hex)

The IP protocol number in the capture may be 254 (captures taken before
issue #59) or 100; the GMTP bytes do not depend on it.

Field decoding follows the legacy Linux x86_64 wire layout of struct
gmtp_hdr (GCC little-endian bitfields, seq and transm_r in host order):
see tests/vectors/README.md.
"""
import struct
import sys
from pathlib import Path

TYPES = ["REQUEST", "REQUESTNOTIFY", "RESPONSE", "REGISTER", "REGISTER_REPLY",
         "ROUTE_NOTIFY", "RELAYQUERY", "RELAYQUERY_REPLY", "DATA", "ACK",
         "DATAACK", "MEDIADESC", "DATAPULL_REQUEST", "DATAPULL_RESPONSE",
         "ELECT_REQUEST", "ELECT_RESPONSE", "CLOSE", "RESET", "FEEDBACK",
         "DELEGATE", "DELEGATE_REPLY"]
VARLEN = {8: 4, 10: 8, 9: 4, 18: 8, 3: 16, 4: 2, 5: 2, 1: 36, 14: 17, 15: 1,
          19: 24, 20: 24, 17: 4}
PROTOS = (100, 254)
PAYLOAD_KEEP = 16


def frames(path):
    d = Path(path).read_bytes()
    e = "<" if d[:4] == b"\xd4\xc3\xb2\xa1" else ">"
    off, n = 24, 0
    while off + 16 <= len(d):
        _, _, incl, orig = struct.unpack(e + "IIII", d[off:off + 16])
        n += 1
        yield n, d[off + 16:off + 16 + incl], orig
        off += 16 + incl


def decode(g):
    b0 = g[0]
    w1 = struct.unpack("<H", g[2:4])[0]
    w2 = struct.unpack("<H", g[4:6])[0]
    f = {
        "version": b0 & 3, "type": (b0 >> 2) & 31,
        "hdrlen": w1 & 0x7FF, "server_rtt": w2 & 0xFFF,
        "pull": (w2 >> 12) & 1, "relay": (w2 >> 13) & 1,
        "sport": struct.unpack(">H", g[6:8])[0],
        "dport": struct.unpack(">H", g[8:10])[0],
        "seq": struct.unpack("<I", g[12:16])[0],
        "transm_r": struct.unpack("<I", g[16:20])[0],
        "flowname": g[20:36].hex(),
    }
    t = f["type"]
    if t in (4, 5):
        f["ucc_type"] = g[36] & 3
        f["nrelays"] = g[37]
    if t == 1:
        f["rn_code"] = g[36] & 3
        f["mcst_port"] = struct.unpack(">H", g[44:46])[0]
        f["reporter_port"] = struct.unpack(">H", g[68:70])[0]
        f["max_nclients"] = g[70]
    if t == 18:
        f["nclients"] = g[40]
    if t == 17:
        f["reset_code"] = g[36]
    return f


def main():
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    seen = set()
    for cap in sys.argv[2:]:
        for n, p, orig in frames(cap):
            if len(p) < 34 or p[12:14] != b"\x08\x00":
                continue
            ip = p[14:]
            ihl = (ip[0] & 15) * 4
            if ip[9] not in PROTOS:
                continue
            g = ip[ihl:]
            if len(g) < 36:
                continue
            f = decode(g)
            t = f["type"]
            if t in seen or t >= len(TYPES):
                continue
            seen.add(t)
            keep = min(len(g), f["hdrlen"] + PAYLOAD_KEEP)
            name = out / f"{t:02d}-{TYPES[t].lower().replace('_', '-')}.hex"
            exp = " ".join(f"{k}={v}" for k, v in f.items())
            name.write_text(
                f"# GMTP {TYPES[t]} captured from the Linux kernel GMTP\n"
                f"# source: {Path(cap).parent.name}/{Path(cap).name} frame {n}\n"
                f"# ip_proto: {ip[9]} gmtp_len_on_wire: {len(g)} kept: {keep}\n"
                f"# expect: {exp}\n"
                f"ip: {ip[:ihl].hex()}\n"
                f"gmtp: {g[:keep].hex()}\n")
            print(name.name, exp)


if __name__ == "__main__":
    main()
