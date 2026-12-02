#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Independent checker for the GMTP-over-UDP golden vectors.

gen_vectors.c builds the bytes with the kernel uapi structs. This script
does NOT use those structs: it re-encodes every vector from the field
values in vectors.json using only the byte tables of
docs/spec/gmtp-over-udp.md (sections 4, 5 and 6), then decodes the bytes
again and checks the shim rules (magic, version, flags, length, options,
checksum). A mismatch means the spec tables and the reference
implementation disagree.

Usage: check_vectors.py [vectors.json]
"""
import ipaddress
import json
import struct
import sys

MAGIC = b"\x0e\x47"
NR_TYPES = 21
FIXED = 36
# variable-part length per type (spec section 5.3, table "Variable part")
VARLEN = {1: 36, 3: 16, 4: 2, 5: 2, 8: 4, 9: 4, 10: 8, 14: 17, 15: 1,
          17: 4, 18: 8, 19: 24, 20: 24}
CRITICAL_OPTS = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06}


def seeded(seed, n):
    return bytes((seed + i * 7) & 0xFF for i in range(n))


def ip4(s):
    return ipaddress.IPv4Address(s).packed  # network order


def csum(data):
    if len(data) % 2:
        data += b"\x00"
    s = sum(struct.unpack("!%dH" % (len(data) // 2), data))
    while s >> 16:
        s = (s & 0xFFFF) + (s >> 16)
    s = ~s & 0xFFFF
    return 0xFFFF if s == 0 else s


def encode_fixed(g):
    """Profile 1 fixed header, spec section 5.2 (byte table)."""
    b = bytearray(FIXED)
    b[0] = (g["version"] & 0x3) | ((g["type"] & 0x1F) << 2)
    struct.pack_into("<H", b, 2, g["hdrlen"] & 0x7FF)
    struct.pack_into("<H", b, 4, g["server_rtt"] & 0xFFF)
    b[5] |= (g["pull"] & 1) << 4 | (g["relay"] & 1) << 5
    struct.pack_into("!H", b, 6, g["sport"])
    struct.pack_into("!H", b, 8, g["dport"])
    struct.pack_into("<I", b, 12, g["seq"])
    struct.pack_into("<I", b, 16, g["transm_r"])
    b[20:36] = bytes.fromhex(g["flowname"])
    return bytes(b)


def encode_relay(r):
    return seeded(r["relay_id_seed"], 16) + ip4(r["relay_ip"])


def encode_variable(t, v):
    """Profile 1 variable parts, spec section 5.3."""
    if t == 1:  # REQUESTNOTIFY
        b = bytearray(36)
        b[0] = v["rn_code"] & 0x3
        b[4:8] = ip4(v["mcst_addr"])
        struct.pack_into("!H", b, 8, v["mcst_port"])
        b[10:26] = seeded(v["relay_id_seed"], 16)
        b[28:32] = ip4(v["reporter_addr"])
        struct.pack_into("!H", b, 32, v["reporter_port"])
        b[34] = v["max_nclients"]
        return bytes(b)
    if t == 3:
        return seeded(v["relay_id_seed"], 16)
    if t in (4, 5):
        out = bytes([v["ucc_type"] & 0x3, v["nrelays"]])
        return out + b"".join(encode_relay(r) for r in v["relays"])
    if t == 8:
        return struct.pack("<I", v["tstamp"])
    if t == 9:
        return struct.pack("<I", v["orig_tstamp"])
    if t == 10:
        return struct.pack("<II", v["tstamp"], v["orig_tstamp"])
    if t == 14:
        return seeded(v["relay_id_seed"], 16) + bytes([v["max_nclients"]])
    if t == 15:
        return bytes([v["elect_code"] & 0x3])
    if t == 17:
        return bytes([v["reset_code"]] + v["reset_data"])
    if t == 18:
        return struct.pack("<IB3x", v["orig_tstamp"], v["nclients"])
    if t in (19, 20):
        return (seeded(v["relay_id_seed"], 16) + ip4(v["relay_ip"])
                + struct.pack("!H2x", v["relay_port"]))
    return b""


def encode_payload(t, v, n):
    if t == 7:
        r = v["payload_relay"]
        return encode_relay(r)
    if t in (8, 10):
        p = bytearray(seeded(v["payload_seed"], n))
        if t == 8 and n == 188:
            p[0] = 0x47
        return bytes(p)
    return b""


def parse_options(opts):
    out, i = [], 0
    while i < len(opts):
        t = opts[i]
        if t == 0x00:
            out.append((t, b""))
            i += 1
            continue
        if i + 2 > len(opts):
            raise ValueError("truncated option")
        ln = opts[i + 1]
        if ln < 2 or i + ln > len(opts):
            raise ValueError("bad option length")
        out.append((t, opts[i + 2:i + ln]))
        i += ln
    return out


def check_shim(u, vec):
    if u[0:2] != MAGIC:
        raise ValueError("magic")
    if u[2] >> 4 != 1:
        raise ValueError("shim version")
    flags = u[2] & 0x0F
    if flags & 0x03:
        raise ValueError("reserved flag set")
    shim_len = u[3] * 4
    if shim_len < 8 or shim_len > len(u):
        raise ValueError("shim length")
    profile = u[4]
    if u[5] != 0:
        raise ValueError("reserved byte")
    k = bool(flags & 0x08)
    c = bool(flags & 0x04)
    if k and profile != 0:
        raise ValueError("K=1 needs profile 0")
    if not k and profile != 1:
        raise ValueError("unknown profile")
    ck = struct.unpack("!H", u[6:8])[0]
    if c:
        z = bytearray(u)
        z[6:8] = b"\x00\x00"
        if csum(bytes(z)) != ck:
            raise ValueError("shim checksum")
    elif ck != 0:
        raise ValueError("checksum field must be zero when C=0")
    for t, val in parse_options(u[8:shim_len]):
        if t not in CRITICAL_OPTS and not t & 0x80:
            raise ValueError("unknown critical option %#x" % t)
        if t == 0x02 and len(val) != 8:
            raise ValueError("KEEPALIVE length")
        if t in (0x03, 0x06) and len(val) != 8:
            raise ValueError("token/cookie length")
    expect = vec["shim"]
    if expect["shim_len_words"] != u[3] or expect["profile"] != profile:
        raise ValueError("shim metadata mismatch")
    if ("K" in expect["flags"]) != k or ("C" in expect["flags"]) != c:
        raise ValueError("flag metadata mismatch")
    return shim_len, k


def check_inner(inner, g):
    # validation rules of spec section 5.4
    if len(inner) < FIXED:
        raise ValueError("short")
    if inner[0] & 0x3 != 1:
        raise ValueError("version")
    t = (inner[0] >> 2) & 0x1F
    if t >= NR_TYPES:
        raise ValueError("type")
    if inner[0] & 0x80 or inner[1] or inner[3] & 0xF8 or inner[5] & 0xC0 or inner[10:12] != b"\0\0":
        raise ValueError("padding bits not zero")
    hdrlen = struct.unpack("<H", inner[2:4])[0] & 0x7FF
    minlen = FIXED + VARLEN.get(t, 0)
    if hdrlen < minlen or hdrlen > len(inner):
        raise ValueError("hdrlen")
    if t in (4, 5):
        n = inner[FIXED + 1]
        if n > 69 or hdrlen < minlen + 20 * n:
            raise ValueError("nrelays")
    if t != g["type"] or hdrlen != g["hdrlen"]:
        raise ValueError("decoded type/hdrlen mismatch")
    if len(inner) - hdrlen != g["payload_len"]:
        raise ValueError("payload length")


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else __file__.replace("check_vectors.py", "vectors.json")
    data = json.load(open(path))
    per_type = {}
    for vec in data["vectors"]:
        u = bytes.fromhex(vec["udp_payload_hex"])
        shim_len, k = check_shim(u, vec)
        if "gmtp" in vec:
            g = vec["gmtp"]
            t = g["type"]
            native = bytes.fromhex(vec["native_ip_payload_hex"])
            enc = encode_fixed(g) + encode_variable(t, g["variable"]) + \
                encode_payload(t, g["variable"], g["payload_len"])
            if enc != native:
                raise SystemExit("%s: spec re-encoding differs from struct bytes\n spec %s\n ref  %s"
                                 % (vec["name"], enc.hex(), native.hex()))
            if u[shim_len:] != native:
                raise SystemExit("%s: inner bytes are not the native IP payload" % vec["name"])
            check_inner(native, g)
            per_type[t] = per_type.get(t, 0) + 1
        elif not k:
            raise SystemExit("%s: profile-0 vector without K" % vec["name"])
    missing = [t for t in range(NR_TYPES) if per_type.get(t, 0) < 2]
    if missing:
        raise SystemExit("types with fewer than two vectors: %s" % missing)
    print("OK: %d vectors, %d packet types x >=2, spec tables match the uapi structs"
          % (len(data["vectors"]), NR_TYPES))


if __name__ == "__main__":
    main()
