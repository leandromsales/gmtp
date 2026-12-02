#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Independent checker for the GMTP-over-UDP golden vectors.

gen_vectors.c builds the bytes with the kernel uapi structs. This script
does NOT use those structs. For every vector it:

1. runs the receive procedure of docs/spec/gmtp-over-udp.md (sections
   4.3, 4.4, 5.4 and 10.2) and compares the verdict (accept, or discard
   with the first failing rule id) with the vector's "expect"/"rule";
2. for vectors with decoded fields, re-encodes the inner packet from the
   fields using only the byte tables of sections 5.2 and 5.3 and checks
   that it equals the struct bytes and the inner bytes of the datagram;
3. for legacy vectors, checks the gateway-normalized form (section 9.2).

It also checks coverage: every packet type has at least two vectors with
decoded fields, and every rule id has at least one negative vector.

Usage: check_vectors.py [vectors.json]
"""
import ipaddress
import json
import struct
import sys

MAGIC = b"\x0e\x47"
NR_TYPES = 21
FIXED = 36
MAX_RELAYS = 69
# variable-part length per type (spec 5.3)
VARLEN = {1: 36, 3: 16, 4: 2, 5: 2, 8: 4, 9: 4, 10: 8, 14: 17, 15: 1,
          17: 4, 18: 8, 19: 24, 20: 24}
UNIMPLEMENTED = {2, 11, 12, 13}            # rule P7
REPEATABLE = {0x00, 0x01, 0x05}
KNOWN = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x84}
# option -> allowed in K=0 for these types (None = any type); K=1 handled apart
CTX_K0 = {0x00: None, 0x01: None, 0x03: None, 0x06: None, 0x84: None,
          0x04: {0, 3}, 0x05: None, 0x07: {9, 14, 15, 16, 17}, 0x08: {0}}
CTX_K1 = {0x00, 0x01, 0x02, 0x03, 0x06, 0x84}
# ADDR6 field id -> packet types (spec 10.2); 3 is reserved
ADDR6_FIELDS = {1: {19, 20}, 2: {1}, 4: {4, 5}, 5: {7}}
RULES = ["S1", "S2", "S3", "S4", "S5", "S6", "S7", "S8", "S9", "S10",
         "O1", "O2", "O3", "O4", "O6", "P1", "P2", "P3", "P4", "P5", "P6",
         "O5", "A1", "P7"]


class Discard(Exception):
    def __init__(self, rule, why):
        super().__init__("%s: %s" % (rule, why))
        self.rule = rule


def seeded(seed, n):
    return bytes((seed + i * 7) & 0xFF for i in range(n))


def ip4(s):
    return ipaddress.IPv4Address(s).packed


def csum(data):
    if len(data) % 2:
        data += b"\x00"
    s = sum(struct.unpack("!%dH" % (len(data) // 2), data))
    while s >> 16:
        s = (s & 0xFFFF) + (s >> 16)
    s = ~s & 0xFFFF
    return 0xFFFF if s == 0 else s


# ---------------------------------------------------------------- encoder
def encode_fixed(g):
    """Profile 1 fixed header, spec 5.2 (byte table)."""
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
    """Profile 1 variable parts, spec 5.3."""
    if t == 1:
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
        return bytes([v["ucc_type"] & 0x3, v["nrelays"]]) + \
            b"".join(encode_relay(r) for r in v["relays"])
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
        return encode_relay(v["payload_relay"])
    if t in (8, 10):
        p = bytearray(seeded(v["payload_seed"], n))
        if t == 8 and n == 188:
            p[0] = 0x47
        return bytes(p)
    return b""


def encode_inner(g):
    t = g["type"]
    return (encode_fixed(g) + encode_variable(t, g["variable"])
            + bytes(g.get("header_extension_len", 0))
            + encode_payload(t, g["variable"], g["payload_len"]))


# ------------------------------------------------------- receive procedure
def parse_options(opts):
    """Syntax (O1), known types (O2), repetition (O3), per-option format (O4)."""
    out, i, seen = [], 0, set()
    while i < len(opts):
        t = opts[i]
        if t == 0x00:
            out.append((t, b""))
            i += 1
            continue
        if i + 2 > len(opts):
            raise Discard("O1", "truncated option header")
        ln = opts[i + 1]
        if ln < 2 or i + ln > len(opts):
            raise Discard("O1", "bad option length %d" % ln)
        out.append((t, opts[i + 2:i + ln]))
        i += ln
    for t, _ in out:
        if t not in KNOWN and not t & 0x80:
            raise Discard("O2", "unknown critical option %#x" % t)
    for t, _ in out:
        if t in KNOWN and t not in REPEATABLE:
            if t in seen:
                raise Discard("O3", "repeated option %#x" % t)
            seen.add(t)
    for t, val in out:
        n = len(val)
        if t == 0x02:   # KEEPALIVE
            if n != 8 or val[0] > 2 or val[1] != 0 or (val[0] == 0 and val[6:8] != b"\0\0"):
                raise Discard("O4", "KEEPALIVE format")
        elif t in (0x03, 0x06):  # PATH_TOKEN, COOKIE
            if n != 8:
                raise Discard("O4", "token/cookie length")
        elif t == 0x04:  # TARGET
            if n < 2 or val[0] not in (4, 6) or n != (8 if val[0] == 4 else 20) \
                    or val[1] != 0 or val[2:4] == b"\0\0":
                raise Discard("O4", "TARGET format")
        elif t == 0x05:  # ADDR6
            if n != 18:
                raise Discard("O4", "ADDR6 length")
        elif t == 0x07:  # CHANNEL
            if n != 2 or val == b"\0\0":
                raise Discard("O4", "CHANNEL format")
        elif t == 0x08:  # UNICAST
            if n != 0:
                raise Discard("O4", "UNICAST length")
        elif t == 0x84:  # ORIGIN
            if n < 2 or val[0] not in (4, 6) or n != (6 if val[0] == 4 else 18):
                raise Discard("O4", "ORIGIN format")
    return out


def check_inner(inner):
    """Spec 5.4 items P1-P6; returns (type, hdrlen, nrelays)."""
    if len(inner) < FIXED:
        raise Discard("P1", "inner shorter than 36")
    ver, t = inner[0] & 0x3, (inner[0] >> 2) & 0x1F
    if ver not in (0, 1):
        raise Discard("P2", "version %d" % ver)
    if t >= NR_TYPES:
        raise Discard("P3", "type %d" % t)
    if inner[0] & 0x80 or inner[1] or inner[3] & 0xF8 or inner[5] & 0xC0 or inner[10:12] != b"\0\0":
        raise Discard("P4", "padding bits")
    hdrlen = struct.unpack("<H", inner[2:4])[0] & 0x7FF
    minlen = FIXED + VARLEN.get(t, 0)
    if hdrlen < minlen or hdrlen > len(inner):
        raise Discard("P5", "hdrlen %d (min %d, len %d)" % (hdrlen, minlen, len(inner)))
    nrelays = 0
    if t in (4, 5):
        nrelays = inner[FIXED + 1]
        if nrelays > MAX_RELAYS or hdrlen < minlen + 20 * nrelays:
            raise Discard("P6", "nrelays %d" % nrelays)
    return t, hdrlen, nrelays


def ipv4_field(inner, t, field, index):
    v = FIXED
    if field == 1:
        return inner[v + 16:v + 20]
    if field == 2:
        return inner[v + 4:v + 8]
    if field == 4:
        o = v + 2 + 20 * index
        return inner[o + 16:o + 20]
    if field == 5:
        h = struct.unpack("<H", inner[2:4])[0] & 0x7FF
        return inner[h + 16:h + 20]
    return None


def receive(u):
    """Spec 4.4 receive procedure. Returns 'accept' or raises Discard."""
    if len(u) < 8:
        raise Discard("S1", "payload < 8")
    if u[0:2] != MAGIC:
        raise Discard("S2", "magic")
    if u[2] >> 4 != 1:
        raise Discard("S3", "SVer")
    flags = u[2] & 0x0F
    if flags & 0x03:
        raise Discard("S4", "reserved flag")
    if u[5] != 0:
        raise Discard("S5", "octet 5")
    shim_len = u[3] * 4
    if shim_len < 8 or shim_len > len(u):
        raise Discard("S6", "Shim Len")
    k, c, profile = bool(flags & 0x08), bool(flags & 0x04), u[4]
    if not c:
        raise Discard("S7", "C=0")
    z = bytearray(u)
    z[6:8] = b"\0\0"
    if csum(bytes(z)) != struct.unpack("!H", u[6:8])[0]:
        raise Discard("S8", "Shim Checksum")
    if (k and profile != 0) or (not k and profile == 0):
        raise Discard("S9", "K/profile")
    if not k and profile != 1:
        raise Discard("S10", "profile %d" % profile)
    opts = parse_options(u[8:shim_len])
    if k:
        if sum(1 for t, _ in opts if t == 0x02) != 1:
            raise Discard("O6", "K=1 needs exactly one KEEPALIVE")
        for t, _ in opts:
            if t in KNOWN and t not in CTX_K1:
                raise Discard("O5", "option %#x not allowed in K=1" % t)
        return "accept"
    inner = u[shim_len:]
    t, hdrlen, nrelays = check_inner(inner)
    for typ, val in opts:
        if typ == 0x02:
            raise Discard("O5", "KEEPALIVE in K=0")
        allowed = CTX_K0.get(typ)
        if allowed is not None and t not in allowed:
            raise Discard("O5", "option %#x not allowed in type %d" % (typ, t))
        if typ == 0x07:
            h = struct.unpack("!H", val)[0]
            if h not in struct.unpack("!HH", inner[6:10]):
                raise Discard("O5", "CHANNEL handle not a port of the packet")
    seen = set()
    for typ, val in opts:
        if typ != 0x05:
            continue
        field, index = val[0], val[1]
        if field not in ADDR6_FIELDS or t not in ADDR6_FIELDS[field]:
            raise Discard("A1", "ADDR6 field %d in type %d" % (field, t))
        if (field == 4 and index >= nrelays) or (field != 4 and index != 0):
            raise Discard("A1", "ADDR6 index")
        if (field, index) in seen:
            raise Discard("A1", "ADDR6 duplicate")
        seen.add((field, index))
        if field == 5 and len(inner) < hdrlen + 20:
            raise Discard("A1", "no relay entry in payload")
        if ipv4_field(inner, t, field, index) != b"\0\0\0\0":
            raise Discard("A1", "IPv4 field not 0.0.0.0")
    if t in UNIMPLEMENTED:
        raise Discard("P7", "type %d not implemented" % t)
    return "accept"


def verdict(u):
    try:
        return receive(u), None
    except Discard as d:
        return "discard", d.rule


# ------------------------------------------------------------------- main
def main():
    path = sys.argv[1] if len(sys.argv) > 1 else __file__.replace("check_vectors.py", "vectors.json")
    data = json.load(open(path))
    per_type, rules_seen, counts, errors = {}, set(), {}, []
    names = set()
    for vec in data["vectors"]:
        name = vec["name"]
        if name in names:
            errors.append("%s: duplicate name" % name)
        names.add(name)
        counts[vec["class"]] = counts.get(vec["class"], 0) + 1
        u = bytes.fromhex(vec["udp_payload_hex"])
        got, rule = verdict(u)
        if got != vec["expect"] or rule != vec.get("rule"):
            errors.append("%s: expected %s/%s, got %s/%s" % (name, vec["expect"], vec.get("rule"), got, rule))
        if vec["class"] == "negative":
            rules_seen.add(vec["rule"])
        if "gmtp" in vec:
            g = vec["gmtp"]
            native = bytes.fromhex(vec["native_ip_payload_hex"])
            enc = encode_inner(g)
            if enc != native:
                errors.append("%s: spec re-encoding differs from struct bytes\n spec %s\n ref  %s"
                              % (name, enc.hex(), native.hex()))
            shim_len = u[3] * 4
            if u[shim_len:] != native:
                errors.append("%s: inner bytes are not the native IP payload" % name)
            if vec["class"] == "positive":
                per_type[g["type"]] = per_type.get(g["type"], 0) + 1
        if vec["class"] == "legacy":
            if vec["gmtp"]["version"] != 0:
                errors.append("%s: legacy vector must have version 0" % name)
            gw = bytes.fromhex(vec["gateway_udp_payload_hex"])
            gv, gr = verdict(gw)
            norm = bytearray(bytes.fromhex(vec["native_ip_payload_hex"]))
            norm[0] = (norm[0] & ~3) | 1
            opts = parse_options(gw[8:gw[3] * 4])
            if gv != "accept" or gw[gw[3] * 4:] != bytes(norm) or not any(t == 0x84 for t, _ in opts):
                errors.append("%s: gateway form must be accepted, version 1, with ORIGIN" % name)
    # mutation test: every single-bit flip in the shim and first inner octets
    # (and the last 8 octets) of an accepted vector must be discarded
    flips = 0
    for vec in data["vectors"]:
        if vec["expect"] != "accept":
            continue
        u = bytearray(bytes.fromhex(vec["udp_payload_hex"]))
        span = sorted(set(range(min(len(u), 96))) | set(range(max(0, len(u) - 8), len(u))))
        for i in span:
            for bit in range(8):
                u[i] ^= 1 << bit
                if verdict(bytes(u))[0] != "discard":
                    errors.append("%s: bit flip at octet %d bit %d accepted" % (vec["name"], i, bit))
                u[i] ^= 1 << bit
                flips += 1
    missing = [t for t in range(NR_TYPES) if per_type.get(t, 0) < 2]
    if missing:
        errors.append("types with fewer than two positive vectors: %s" % missing)
    untested = [r for r in RULES if r not in rules_seen]
    if untested:
        errors.append("rules without a negative vector: %s" % untested)
    if data.get("counts") and data["counts"] != counts:
        errors.append("counts %s differ from vectors %s" % (data["counts"], counts))
    if errors:
        raise SystemExit("FAIL\n" + "\n".join(errors))
    print("OK: %d vectors (%s); %d packet types x >=2; %d rule ids each with a negative vector; "
          "%d single-bit mutants all discarded; spec tables match the uapi structs"
          % (len(data["vectors"]), ", ".join("%s %d" % kv for kv in sorted(counts.items())),
             NR_TYPES, len(RULES), flips))


if __name__ == "__main__":
    main()
