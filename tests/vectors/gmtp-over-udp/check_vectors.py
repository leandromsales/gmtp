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
# rule ids in evaluation order (spec 4.4); R1 is stage 3 of 6.4 (relay), B1 is
# the reporter bootstrap of 8.5
RULES = ["S1", "S2", "S3", "S4", "S5", "S6", "S7", "S8", "S9", "S10",
         "O1", "O2", "O3", "O4", "O6", "O7", "P1", "P2", "P3", "P4", "P5", "P6",
         "O5", "A1", "P7", "R1", "B1"]
ORIGIN_PROTOS = (100, 254, 17)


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
            if n < 2 or val[0] not in (4, 6) or n != (6 if val[0] == 4 else 18) \
                    or val[1] not in ORIGIN_PROTOS:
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
    """The IPv4 field that ADDR6 `field` replaces (spec 10.2), or None when the
    four octets are not all inside the packet (the explicit Index and payload
    checks of rule A1 own that case, so that each is tested on its own)."""
    v = FIXED
    if field == 1:
        r = inner[v + 16:v + 20]
    elif field == 2:
        r = inner[v + 4:v + 8]
    elif field == 4:
        o = v + 2 + 20 * index
        r = inner[o + 16:o + 20]
    elif field == 5:
        h = struct.unpack("<H", inner[2:4])[0] & 0x7FF
        r = inner[h + 16:h + 20]
    else:
        return None
    return r if len(r) == 4 else None


def match_pairing(pairings, handle, frm, sport):
    """Relay handle table (spec 8.5): returns (pairing, 'c2r' | 'r2c') or None."""
    for p in pairings:
        cp = p["client_gmtp_port"]
        if handle == p["h_r"] and frm == p["client"] and cp in (None, sport):
            return p, "c2r"
        if handle == p["h_c"] and frm == p["reporter"] and sport == p["reporter_gmtp_port"]:
            return p, "r2c"
    return None


def receive(u, ctx=None, unimpl=UNIMPLEMENTED):
    """Spec 4.4 receive procedure. Returns 'accept' or raises Discard.

    ctx is None for a stateless receiver (a codec), or a dict with "role"
    ("relay" or "endpoint"), "from" (the source UDP endpoint) and, for a
    relay, "pairings" (its handle table, spec 8.5)."""
    ctx = ctx or {}
    role = ctx.get("role")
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
        ka = [val for t, val in opts if t == 0x02]
        if not ka:
            raise Discard("O6", "K=1 needs a KEEPALIVE")
        (kav,) = ka          # O3 allows at most one
        kind, size = kav[0], struct.unpack("!H", kav[6:8])[0]
        if (kind == 1 and size != 0 and size != len(u)) or (kind == 2 and len(u) != shim_len):
            raise Discard("O7", "probe size %d / body for kind %d" % (size, kind))
        for t, _ in opts:
            if t in KNOWN and t not in CTX_K1:
                raise Discard("O5", "option %#x not allowed in K=1" % t)
        return "accept"
    inner = u[shim_len:]
    t, hdrlen, nrelays = check_inner(inner)
    sport, dport = struct.unpack("!HH", inner[6:10])
    handle = None
    for typ, val in opts:
        if typ == 0x02:
            raise Discard("O5", "KEEPALIVE in K=0")
        allowed = CTX_K0.get(typ)
        if allowed is not None and t not in allowed:
            raise Discard("O5", "option %#x not allowed in type %d" % (typ, t))
        if typ == 0x07:
            handle = struct.unpack("!H", val)[0]
            # direction rule (8.5): towards a relay the handle is the dport, from
            # a relay it is the sport; a stateless receiver accepts either
            want = {"relay": (dport,), "endpoint": (sport,)}.get(role, (sport, dport))
            if handle not in want:
                raise Discard("O5", "CHANNEL handle %d not %s" % (handle, role or "a port"))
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
        replaced = ipv4_field(inner, t, field, index)
        if replaced is not None and replaced != b"\0\0\0\0":
            raise Discard("A1", "IPv4 field not 0.0.0.0")
    if t in unimpl:
        raise Discard("P7", "type %d not implemented" % t)
    if role == "relay" and handle is not None and "pairings" in ctx:
        if match_pairing(ctx["pairings"], handle, ctx["from"], sport) is None:
            raise Discard("R1", "handle %d not allocated to %s / GMTP port %d" % (handle, ctx["from"], sport))
    return "accept"


def verdict(u, ctx=None, unimpl=UNIMPLEMENTED):
    try:
        return receive(u, ctx, unimpl), None
    except Discard as d:
        return "discard", d.rule


# ------------------------------------------------- relay and reporter models
def split(u):
    shim_len = u[3] * 4
    return parse_options(u[8:shim_len]), u[shim_len:]


def make_datagram(opts_bytes, inner):
    """shim (C=1, Profile 1) + options padded with PAD1 + inner, checksum set."""
    o = bytes(opts_bytes) + b"\x00" * ((-len(opts_bytes)) % 4)
    d = bytearray(MAGIC + bytes([0x14, (8 + len(o)) // 4, 1, 0, 0, 0]) + o + inner)
    c = csum(bytes(d))
    d[6:8] = struct.pack("!H", c)
    return bytes(d)


def with_ports(inner, sport, dport):
    b = bytearray(inner)
    b[6:10] = struct.pack("!HH", sport, dport)
    return bytes(b)


def opt_channel(h):
    return bytes([0x07, 4]) + struct.pack("!H", h)


def relay_forward(u, pairings, frm):
    """Spec 8.5 steps 3 and 4: what a relay sends for a channel packet.
    Returns (destination endpoint, datagram). Only CHANNEL is added; no
    option of the received datagram is copied (per-hop options)."""
    opts, inner = split(u)
    (handle,) = [struct.unpack("!H", v)[0] for t, v in opts if t == 0x07]
    sport = struct.unpack("!H", inner[6:8])[0]
    m = match_pairing(pairings, handle, frm, sport)
    p, way = m
    if way == "c2r":
        out = with_ports(inner, p["h_c"], p["reporter_gmtp_port"])
        return p["reporter"], make_datagram(opt_channel(p["h_c"]), out)
    out = with_ports(inner, p["h_r"], p["client_gmtp_port"])
    return p["client"], make_datagram(opt_channel(p["h_r"]), out)


def tree_forward(u, clients):
    """Spec 8.4: a relay-to-client copy of a server-originated packet."""
    (c,) = clients
    _, inner = split(u)
    out = with_ports(inner, c["request_dport"], c["client_gmtp_port"])
    return c["peer"], make_datagram(b"", out)


def reporter_bootstrap(st, frm, u):
    """Spec 8.5 / 6.4 stage 3 at the reporter. Returns (action, code, rule)."""
    try:
        receive(u, {"role": "endpoint", "from": frm})
    except Discard as d:
        return "discard", None, d.rule
    opts, inner = split(u)
    t = (inner[0] >> 2) & 0x1F
    sport, dport = struct.unpack("!HH", inner[6:10])
    chans = [struct.unpack("!H", v)[0] for ty, v in opts if ty == 0x07]
    if (t != 14 or frm != st["relay_endpoint"] or not chans or dport != st["local_gmtp_port"]
            or inner[20:36].hex() != st["flowname"]):
        return "discard", None, "B1"
    hc = sport
    seq = struct.unpack("<I", inner[12:16])[0]
    # an entry that has been idle for IDLE_TIMEOUT or more has expired (spec 8.5 step 4)
    live = [e for e in st["entries"] if e["idle_ms"] < st["idle_timeout_ms"]]
    replaced = False
    same = [e for e in live if e["h_c"] == hc]
    if same:
        (e,) = same
        if e["seq"] == seq:
            return "existing-entry", 0, None        # retransmission: ACCEPT again, no new entry
        live = [e for e in live if e["h_c"] != hc]  # handle reused for another client: replace
        replaced = True
    # "not a reporter" (max_nclients 0) and "full" are one test: 0 entries >= 0 slots
    if len(live) >= st["max_nclients"]:
        return "reject", 1, None                    # REJECT
    return ("replace-entry" if replaced else "create-entry"), 0, None


def client_on_elect_response(code, given_up=False):
    """Spec 8.5 step 3a: only ACCEPT before give-up opens the channel; a late
    ELECT_RESPONSE after give-up is ignored; any other code closes the channel."""
    if given_up:
        return "ignore-late-response"
    return "open-channel" if code == 0 else "close-channel-fallback"


def check_next_ack(vec, pairings, via_channel, errors):
    """The client's next ACK: to the relay without CHANNEL after a failed
    bootstrap (8.5 step 3a), through the channel after ACCEPT (step 3)."""
    name, cs = vec["name"], vec["client_state"]
    ack = bytes.fromhex(vec["client_next_ack_udp_payload_hex"])
    if vec["client_next_ack_to"] != cs["relay_endpoint"]:
        errors.append("%s: the next ACK must go to the relay's UDP endpoint" % name)
    v = verdict(ack, {"role": "relay", "from": pairings[0]["client"], "pairings": pairings})
    if v[0] != "accept":
        errors.append("%s: the next ACK must be a valid datagram at the relay: %s" % (name, v))
        return
    o, inn = split(ack)
    sport, dport = struct.unpack("!HH", inn[6:10])
    want_dport = cs["h_r"] if via_channel else cs["request_dport"]
    if (inn[0] >> 2) & 0x1F != 9 or (sport, dport) != (cs["client_gmtp_port"], want_dport):
        errors.append("%s: the next ACK must be type 9 from the client's port to dport %d" % (name, want_dport))
    chan = [struct.unpack("!H", val)[0] for t, val in o if t == 0x07]
    if via_channel and chan != [cs["h_r"]]:
        errors.append("%s: an ACK on the channel carries CHANNEL H_r" % name)
    if not via_channel and [t for t, _ in o if t not in (0x00, 0x03)]:
        errors.append("%s: the fallback ACK carries only PATH_TOKEN (no CHANNEL)" % name)


def check_client(vec, errors):
    """Client side of the reporter bootstrap (spec 8.5 step 3a)."""
    name, cs, rst = vec["name"], vec["client_state"], vec["relay_state"]
    pairings = rst["pairings"]
    failed = {"pairing": "failed", "handles_free": True, "handles_reusable_after_ms": rst["cooldown_ms"]}
    def check_elect_response(want_code):
        u = bytes.fromhex(vec["udp_payload_hex"])
        v = verdict(u, {"role": "relay", "from": vec["from"], "pairings": pairings})
        if v[0] != "accept":
            errors.append("%s: the relay must accept the reporter's ELECT_RESPONSE: %s" % (name, v))
            return None
        to, out = relay_forward(u, pairings, vec["from"])
        if to != vec["forwarded_to"] or out != bytes.fromhex(vec["forwarded_udp_payload_hex"]):
            errors.append("%s: the forwarded ELECT_RESPONSE differs from the spec 8.5 rewrite" % name)
        _, rin = split(out)
        if rin[36] != want_code:
            errors.append("%s: the vector must carry elect_code %d" % (name, want_code))
        if verdict(out, {"role": "endpoint", "from": cs["relay_endpoint"]})[0] != "accept":
            errors.append("%s: the forwarded ELECT_RESPONSE must be a valid datagram at the client" % name)
        if (rin[20:36].hex() != cs["flowname"] or struct.unpack("!HH", rin[6:10]) != (cs["h_r"], cs["client_gmtp_port"])):
            errors.append("%s: forwarded ELECT_RESPONSE must come from H_r to the client's port with the flow's flowname" % name)
        return rin

    def check_give_up_sends():
        sends = vec["client_sends"]
        times = [i * cs["elect_request_interval_ms"] for i in range(cs["elect_request_retries"] + 1)]
        if [x["t_ms"] for x in sends] != times:
            errors.append("%s: transmissions must be at %s ms" % (name, times))
        if vec["give_up_at_ms"] != (cs["elect_request_retries"] + 1) * cs["elect_request_interval_ms"]:
            errors.append("%s: the client gives up one interval after the last transmission" % name)
        if rst["setup_timeout_ms"] <= vec["give_up_at_ms"]:
            errors.append("%s: the relay's setup timeout must exceed the client's give-up time" % name)
        first = sends[0]["udp_payload_hex"]
        if any(x["udp_payload_hex"] != first or x["to"] != cs["relay_endpoint"] for x in sends):
            errors.append("%s: retransmissions must be byte-identical (same seq) and go to the relay" % name)
        u0 = bytes.fromhex(first)
        v0 = verdict(u0, {"role": "relay", "from": pairings[0]["client"], "pairings": pairings})
        _, inn = split(u0)
        if v0[0] != "accept" or (inn[0] >> 2) & 0x1F != 14 \
                or struct.unpack("!HH", inn[6:10]) != (cs["client_gmtp_port"], cs["h_r"]):
            errors.append("%s: transmissions must be the client's ELECT_REQUEST to H_r" % name)

    pending = {"pairing": "pending-confirm", "setup_timer_stopped": True,
               "confirm_timeout_ms": rst["confirm_timeout_ms"]}
    if vec["case"] in ("reject", "accept"):
        rin = check_elect_response(1 if vec["case"] == "reject" else 0)
        if rin is None:
            return
        action = client_on_elect_response(rin[36])
        if rin[36] != 0:
            want_relay = failed
        else:
            if vec.get("relay_after_accept") != pending:
                errors.append("%s: after forwarding ACCEPT the pairing is pending-confirm, got %s"
                              % (name, vec.get("relay_after_accept")))
            want_relay = {"pairing": "established", "confirm_timer_stopped": True}
    elif vec["case"] == "no-answer":
        check_give_up_sends()
        action = "close-channel-fallback"
        want_relay = dict(failed, failed_by="setup-timeout")
    elif vec["case"] == "late-accept":
        check_give_up_sends()
        if not (vec["give_up_at_ms"] < vec["late_response_at_ms"] < rst["setup_timeout_ms"]):
            errors.append("%s: the late ACCEPT must arrive after give-up and before the setup timeout" % name)
        rin = check_elect_response(0)
        if rin is None:
            return
        action = client_on_elect_response(rin[36], given_up=True)
        if vec.get("relay_after_accept") != pending:
            errors.append("%s: after forwarding the late ACCEPT the pairing is pending-confirm, got %s"
                          % (name, vec.get("relay_after_accept")))
        want_relay = dict(failed, failed_by="fallback-ack")
    else:
        errors.append("%s: unknown case" % name)
        return
    if vec["client_action"] != action:
        errors.append("%s: client_action %s, model says %s" % (name, vec["client_action"], action))
    if vec["relay_after"] != want_relay:
        errors.append("%s: relay_after %s, model says %s" % (name, vec["relay_after"], want_relay))
    check_next_ack(vec, pairings, action == "open-channel", errors)


def check_reply(st, u, reply, code):
    """The ELECT_RESPONSE of spec 8.5: fields that the spec fixes."""
    errs = []
    verdict_r = verdict(reply, {"role": "relay"})
    if verdict_r[0] != "accept":
        errs.append("reply is not a valid datagram: %s" % (verdict_r,))
        return errs
    _, rin = split(u)
    ropts, rep = split(reply)
    sport, dport = struct.unpack("!HH", rep[6:10])
    hc = struct.unpack("!H", rin[6:8])[0]
    if (rep[0] & 3, (rep[0] >> 2) & 0x1F) != (1, 15):
        errs.append("reply must be version 1 type 15")
    if (sport, dport) != (st["local_gmtp_port"], hc):
        errs.append("reply ports must be (local port, H_c)")
    if rep[20:36] != rin[20:36] or rep[12:16] != rin[12:16]:
        errs.append("reply must copy flowname and seq")
    if len(rep) != 37 or rep[36] != code:
        errs.append("reply must be 37 octets with elect_code %d" % code)
    if [t for t, _ in ropts if t > 1] != [0x07] or [struct.unpack("!H", v)[0] for t, v in ropts if t == 7] != [hc]:
        errs.append("reply must carry exactly CHANNEL(H_c)")
    return errs


def selftest_check_reply(vectors, errors):
    """Negative control for check_reply(): a correct reply passes and each
    single deviation of a field that the spec fixes (8.5 step 4) is reported."""
    vec = next(v for v in vectors if v["name"] == "BOOT-accept-new")
    st, u = vec["reporter_state"], bytes.fromhex(vec["udp_payload_hex"])
    good = bytes.fromhex(vec["reply_udp_payload_hex"])
    if check_reply(st, u, good, 0):
        errors.append("check_reply rejects the correct reply: %s" % check_reply(st, u, good, 0))
        return 0
    gopts, ginner = split(good)
    hc = struct.unpack("!H", ginner[6 + 2:6 + 4])[0]
    for what, o in (("PAD1 padding", opt_channel(hc) + b"\0" * 4), ("PADN padding", opt_channel(hc) + bytes([1, 4, 0, 0]))):
        if check_reply(st, u, make_datagram(o, ginner), 0):
            errors.append("check_reply rejects a correct reply with %s" % what)

    def with_inner(i):
        return make_datagram(opt_channel(hc), bytes(i))

    def patch(off, val):
        i = bytearray(ginner)
        i[off:off + len(val)] = val
        return with_inner(i)
    bad = {
        "version 0": patch(0, bytes([ginner[0] & ~3])),
        "type 14": patch(0, bytes([(ginner[0] & 3) | (14 << 2)])),
        "sport": patch(6, struct.pack("!H", 61235)),
        "dport": patch(8, struct.pack("!H", 52114)),
        "seq": patch(12, struct.pack("<I", 7)),
        "flowname": patch(20, b"\xAA" + ginner[21:36]),
        "elect_code": patch(36, bytes([2])),
        "extra payload": with_inner(ginner + b"\0"),
        "short": with_inner(ginner[:36]),
        "no CHANNEL": make_datagram(b"", ginner),
        "wrong handle": make_datagram(opt_channel(hc + 1), ginner),
        "extra option": make_datagram(opt_channel(hc) + bytes([0x03, 10]) + bytes(8), ginner),
    }
    n = 0
    for what, reply in bad.items():
        if reply is None:
            continue
        # the datagram must still be a valid one, so that only the reply rules can object
        if check_reply(st, u, reply, 0) == []:
            errors.append("check_reply accepts a reply with a bad %s" % what)
        n += 1
    return n


def check_scenario(vec, errors):
    name, kind = vec["name"], vec["kind"]
    u = bytes.fromhex(vec.get("udp_payload_hex", ""))
    if kind == "relay-forward":
        st = vec["relay_state"]
        ctx = {"role": "relay", "from": vec["from"], "pairings": st["pairings"]}
        v = verdict(u, ctx)
        if v[0] != "accept":
            errors.append("%s: relay must accept the inbound datagram, got %s" % (name, v))
            return
        to, out = relay_forward(u, st["pairings"], vec["from"])
        if to != vec["forwarded_to"] or out != bytes.fromhex(vec["forwarded_udp_payload_hex"]):
            errors.append("%s: forwarded datagram differs from the spec 8.5 rewrite\n spec %s\n vec  %s"
                          % (name, out.hex(), vec["forwarded_udp_payload_hex"]))
        v = verdict(out, {"role": "endpoint", "from": "relay"})
        if v[0] != "accept":
            errors.append("%s: forwarded datagram is not accepted by its receiver: %s" % (name, v))
        # the per-hop options of the inbound leg must be gone
        fo, _ = split(out)
        if [t for t, _ in fo if t not in (0x00, 0x07)]:
            errors.append("%s: forwarded datagram carries options other than CHANNEL" % name)
    elif kind == "tree-forward":
        v = verdict(u)
        if v[0] != "accept":
            errors.append("%s: inbound datagram must be accepted, got %s" % (name, v))
        to, out = tree_forward(u, vec["relay_state"]["clients"])
        if to != vec["forwarded_to"] or out != bytes.fromhex(vec["forwarded_udp_payload_hex"]):
            errors.append("%s: forwarded datagram differs from the spec 8.4 rewrite\n spec %s\n vec  %s"
                          % (name, out.hex(), vec["forwarded_udp_payload_hex"]))
        if verdict(out)[0] != "accept":
            errors.append("%s: forwarded datagram is not accepted" % name)
    elif kind == "relay-answer":
        out = bytes.fromhex(vec["forwarded_udp_payload_hex"])
        if verdict(u)[0] != "accept" or verdict(out)[0] != "accept":
            errors.append("%s: REQUEST and REQUESTNOTIFY must both be accepted" % name)
            return
        iopts, iin = split(u)
        oopts, oin = split(out)
        isp, idp = struct.unpack("!HH", iin[6:10])
        osp, odp = struct.unpack("!HH", oin[6:10])
        c = vec["relay_state"]["clients"][0]
        ok = ((oin[0] >> 2) & 0x1F) == 1 and (osp, odp) == (idp, isp) \
            and (isp, idp) == (c["client_gmtp_port"], c["request_dport"]) \
            and oin[20:36] == iin[20:36] and vec["forwarded_to"] == vec["from"]
        if any(t == 0x08 for t, _ in iopts):
            ok = ok and oin[36 + 4:36 + 8] == b"\0\0\0\0" and oin[36 + 8:36 + 10] == b"\0\0"
        if [t for t, _ in oopts if t > 1] != [0x06]:
            ok = False
        if not ok:
            errors.append("%s: REQUESTNOTIFY must swap the REQUEST ports, copy the flowname, "
                          "announce no multicast channel after UNICAST and carry only a COOKIE" % name)
    elif kind == "client-bootstrap":
        check_client(vec, errors)
    elif kind == "reporter-bootstrap":
        st = vec["reporter_state"]
        action, code, rule = reporter_bootstrap(st, vec["from"], u)
        if action != vec["action"] or rule != vec.get("rule"):
            errors.append("%s: expected %s/%s, model says %s/%s" % (name, vec["action"], vec.get("rule"), action, rule))
        if vec["expect"] != ("discard" if action == "discard" else "accept"):
            errors.append("%s: expect field disagrees with the action" % name)
        if action != "discard":
            if code != vec["elect_code"]:
                errors.append("%s: elect_code %s, model says %s" % (name, vec["elect_code"], code))
            errors.extend("%s: %s" % (name, e) for e in check_reply(st, u, bytes.fromhex(vec["reply_udp_payload_hex"]), code))
    else:
        errors.append("%s: unknown scenario kind %s" % (name, kind))


def raw_complement(u):
    z = bytearray(u)
    z[6:8] = b"\0\0"
    b = bytes(z) + (b"\0" if len(z) % 2 else b"")
    t = sum(struct.unpack("!%dH" % (len(b) // 2), b))
    while t >> 16:
        t = (t & 0xFFFF) + (t >> 16)
    return ~t & 0xFFFF


# EXPECTED rule for a recomputed-checksum flip of one shim octet 0..5 (spec 4.2, 4.4)
def shim_flip_rule(u, octet, bit):
    k = bool(u[2] & 0x08)
    if octet in (0, 1):
        return "S2"
    if octet == 2:
        return {7: "S3", 6: "S3", 5: "S3", 4: "S3", 3: "S9", 2: "S7", 1: "S4", 0: "S4"}[bit]
    if octet == 4:
        new = u[4] ^ (1 << bit)
        return "S9" if (k or new == 0) else "S10"
    if octet == 5:
        return "S5"
    return None


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else __file__.replace("check_vectors.py", "vectors.json")
    data = json.load(open(path))
    per_type, rules_seen, counts, errors = {}, set(), {}, []
    rules_by = {"negative": set(), "conditional": set(), "scenario": set()}
    names = set()
    zero_sum_accept = zero_sum_field0 = 0
    for vec in data["vectors"]:
        name, cl = vec["name"], vec["class"]
        if name in names:
            errors.append("%s: duplicate name" % name)
        names.add(name)
        counts[cl] = counts.get(cl, 0) + 1
        u = bytes.fromhex(vec.get("udp_payload_hex", ""))
        ctx = vec.get("context")
        if cl == "conditional":
            # well-formed packet of a type that some endpoints do not implement
            exp = vec["expect_if_unimplemented"]
            got = verdict(u)
            if got != (exp["result"], exp["rule"]) or exp["rule"] != "P7":
                errors.append("%s: endpoint without the type: expected %s, got %s" % (name, exp, got))
            if verdict(u, None, set()) != ("accept", None) or vec["expect"] != "accept":
                errors.append("%s: endpoint that implements the type must accept" % name)
            rules_seen.add(exp["rule"])
            rules_by["conditional"].add(exp["rule"])
        elif cl == "scenario":
            check_scenario(vec, errors)
            if vec.get("rule"):
                rules_seen.add(vec["rule"])
                rules_by["scenario"].add(vec["rule"])
        else:
            got, rule = verdict(u, ctx)
            if got != vec["expect"] or rule != vec.get("rule"):
                errors.append("%s: expected %s/%s, got %s/%s" % (name, vec["expect"], vec.get("rule"), got, rule))
            if cl == "negative":
                rules_seen.add(vec["rule"])
                rules_by["negative"].add(vec["rule"])
                if vec["rule"] in ("R1",) and not (ctx and "pairings" in ctx):
                    errors.append("%s: R1 vectors need a relay context" % name)
        if len(u) >= 8 and u[6:8] == b"\xff\xff" and raw_complement(u) == 0 and vec["expect"] == "accept":
            zero_sum_accept += 1
        if len(u) >= 8 and u[6:8] == b"\x00\x00" and raw_complement(u) == 0 and u[2] & 4:
            zero_sum_field0 += 1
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
            if cl in ("positive", "conditional"):
                per_type[g["type"]] = per_type.get(g["type"], 0) + 1
        if cl == "legacy":
            if vec["gmtp"]["version"] != 0:
                errors.append("%s: legacy vector must have version 0" % name)
            gw = bytes.fromhex(vec["gateway_udp_payload_hex"])
            gv, gr = verdict(gw)
            norm = bytearray(bytes.fromhex(vec["native_ip_payload_hex"]))
            norm[0] = (norm[0] & ~3) | 1
            opts = parse_options(gw[8:gw[3] * 4])
            if gv != "accept" or gw[gw[3] * 4:] != bytes(norm) or not any(t == 0x84 for t, _ in opts):
                errors.append("%s: gateway form must be accepted, version 1, with ORIGIN" % name)
    # builders that send version 0 (spec 5.1): one legacy vector each
    legacy_names = {v["name"] for v in data["vectors"] if v["class"] == "legacy"}
    for need in ("LEGACY-REGISTER_REPLY-server", "LEGACY-REGISTER_REPLY-open", "LEGACY-RESET-ctl",
                 "LEGACY-ACK-ctl", "LEGACY-ELECT_RESPONSE-ctl", "LEGACY-DELEGATE"):
        if need not in legacy_names:
            errors.append("missing legacy vector %s" % need)
    if not zero_sum_accept:
        errors.append("no accepted vector whose checksum is computed as 0x0000 and sent as 0xFFFF")
    if not zero_sum_field0:
        errors.append("no negative vector with a computed checksum of 0x0000 sent as 0x0000")

    selftest = selftest_check_reply(data["vectors"], errors)
    for need in ("CLIENT-REJECT", "CLIENT-NO-ANSWER", "CLIENT-ACCEPT", "CLIENT-ACCEPT-AFTER-GIVE-UP", "BOOT-reject-capacity1-full", "BOOT-expired-idle-75000"):
        if need not in names:
            errors.append("missing scenario vector %s" % need)

    # Mutation test 1 (checksum level): every single-bit flip in the first 96
    # octets and in the last 8 octets of an accepted vector (positive, boundary
    # and legacy vectors; for a datagram shorter than 104 octets this is every
    # octet), with the checksum NOT updated, must be discarded. This shows that any one-bit
    # error is detected by the Shim Checksum or by an earlier rule; it mostly
    # exercises S8.
    flips, by_s8 = 0, 0
    # Mutation test 2 (structural level): flip one bit of shim octets 0..5, then
    # RECOMPUTE the checksum; the verdict must be the rule that the spec
    # assigns to that field.
    classified = 0
    for vec in data["vectors"]:
        if vec["class"] not in ("positive", "boundary", "legacy") or vec["expect"] != "accept":
            continue
        base_u = bytes.fromhex(vec["udp_payload_hex"])
        u = bytearray(base_u)
        span = sorted(set(range(min(len(u), 96))) | set(range(max(0, len(u) - 8), len(u))))
        for i in span:
            for bit in range(8):
                u[i] ^= 1 << bit
                v = verdict(bytes(u))
                if v[0] != "discard":
                    errors.append("%s: bit flip at octet %d bit %d accepted" % (vec["name"], i, bit))
                by_s8 += v[1] == "S8"
                u[i] ^= 1 << bit
                flips += 1
        for octet in (0, 1, 2, 4, 5):
            for bit in range(8):
                m = bytearray(base_u)
                m[octet] ^= 1 << bit
                m[6:8] = b"\0\0"
                m[6:8] = struct.pack("!H", csum(bytes(m)))
                want = shim_flip_rule(base_u, octet, bit)
                got = verdict(bytes(m))
                if got != ("discard", want):
                    errors.append("%s: recomputed flip octet %d bit %d: expected %s, got %s"
                                  % (vec["name"], octet, bit, want, got))
                classified += 1
    missing = [t for t in range(NR_TYPES) if per_type.get(t, 0) < 2]
    if missing:
        errors.append("types with fewer than two vectors with decoded fields: %s" % missing)
    untested = [r for r in RULES if r not in rules_seen]
    if untested:
        errors.append("rules without a negative vector: %s" % untested)
    if data.get("counts") and data["counts"] != counts:
        errors.append("counts %s differ from vectors %s" % (data["counts"], counts))
    if errors:
        raise SystemExit("FAIL\n" + "\n".join(errors))
    only_other = sorted((rules_by["conditional"] | rules_by["scenario"]) - rules_by["negative"])
    print("OK: %d vectors (%s); %d packet types x >=2; %d rule ids: %d with a negative vector, %d only with "
          "a conditional or scenario vector (%s); "
          "%d single-bit mutants (first 96 and last 8 octets of each accepted datagram) discarded (%d by S8, %d by an earlier rule); "
          "%d recomputed-checksum shim flips classified to the right rule; "
          "check_reply rejects %d deviating replies; spec tables match the uapi structs"
          % (len(data["vectors"]), ", ".join("%s %d" % kv for kv in sorted(counts.items())),
             NR_TYPES, len(RULES), len(rules_by["negative"]), len(only_other), ", ".join(only_other),
             flips, by_s8, flips - by_s8, classified, selftest))


if __name__ == "__main__":
    main()
