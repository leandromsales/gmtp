#!/usr/bin/env python3
"""Drive every GMTP-over-UDP golden vector through the portable C receiver.

Usage: check-udp-core.py VECTORS_JSON OUTDIR TEST_UDP [EMULATOR...]
Exit 77 when VECTORS_JSON is missing (ctest SKIP).
"""
import ipaddress
import json
import os
import subprocess
import sys
import tempfile


def parse_endpoint(s):
    host, port = s.rsplit(":", 1)
    return host, int(port)


def handle_fields(pair, which):
    # which is "client" or "reporter"
    ep, port_key, h_key = {
        "client": ("client", "client_gmtp_port", "h_r"),
        "reporter": ("reporter", "reporter_gmtp_port", "h_c"),
    }[which]
    host, udp_port = parse_endpoint(pair[ep])
    # For a datagram sent TO the relay, CHANNEL equals inner dport = h_r (client)
    # or the reporter-side handle. Store both handles.
    return None


def context_fields(v):
    fields = []
    ctx = v.get("context") or {}
    role = ctx.get("role") or ""
    # Scenario B1 discards use reporter_state / from rather than context.
    if v.get("class") == "scenario" and v.get("rule") == "B1":
        rs = v.get("reporter_state") or {}
        port = rs.get("local_gmtp_port", rs.get("gmtp_port"))
        if port is not None:
            fields.append("reporter_port=%s" % port)
        if rs.get("flowname"):
            fields.append("flowname=%s" % rs["flowname"])
        if v.get("from"):
            fields.append("from=%s" % v["from"])
        fields.append("from_known_relay=%d" % (
            1 if v.get("from") and v.get("from") == rs.get("relay_endpoint") else 0))
        entries = rs.get("entries") or []
        fields.append("has_connection=%d" % (1 if entries else 0))
        return "reporter", fields

    if not ctx:
        if v.get("class") == "conditional":
            return "none", ["unimpl=default"]
        return "none", []

    if role == "endpoint":
        role = "endpoint"
    fields = []
    if ctx.get("from"):
        fields.append("from=%s" % ctx["from"])
    for pair in ctx.get("pairings") or []:
        chost, cudp = parse_endpoint(pair["client"])
        rhost, rudp = parse_endpoint(pair["reporter"])
        # handle=H,gmtp,ip,udp,from_client
        fields.append("handle=%s,%s,%s,%s,1" % (
            pair["h_r"], pair["client_gmtp_port"], chost, cudp))
        fields.append("handle=%s,%s,%s,%s,0" % (
            pair["h_c"], pair["reporter_gmtp_port"], rhost, rudp))
    return role or "none", fields


def expect_of(v):
    if v.get("class") == "conditional":
        extra = v.get("expect_if_unimplemented") or {}
        return extra.get("result", "discard"), extra.get("rule", "P7")
    return v.get("expect", "accept"), v.get("rule") or "-"


def main(argv):
    if len(argv) < 4:
        print(__doc__)
        return 2
    path, outdir, cmd = argv[1], argv[2], argv[3:]
    if not os.path.exists(path):
        print("SKIP: %s not present" % path)
        return 77
    with open(path, encoding="utf-8") as f:
        doc = json.load(f)
    os.makedirs(outdir, exist_ok=True)
    batch = os.path.join(outdir, "udp-core.batch")
    n = 0
    with open(batch, "w", encoding="ascii") as out:
        for v in doc["vectors"]:
            hexpayload = v.get("udp_payload_hex")
            if not hexpayload:
                sends = v.get("client_sends") or []
                if sends and sends[0].get("udp_payload_hex"):
                    hexpayload = sends[0]["udp_payload_hex"]
                else:
                    raise SystemExit("vector %s has no udp_payload_hex" % v["name"])
            expect, rule = expect_of(v)
            role, fields = context_fields(v)
            cols = [v["name"], expect, rule, hexpayload, role] + fields
            out.write("\t".join(cols) + "\n")
            n += 1
    print("%d vectors written to %s" % (n, batch), flush=True)
    return subprocess.call(cmd + ["batch", batch])


if __name__ == "__main__":
    sys.exit(main(sys.argv))
