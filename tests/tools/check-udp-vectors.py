#!/usr/bin/env python3
"""Run the GMTP-over-UDP Profile 1 vectors through the C wire codec.

Reads tests/vectors/gmtp-over-udp/vectors.json (PR #125, issue #62), turns
the inner GMTP packet of every vector into the .hex format of
tests/vectors/ (with a synthetic IPv4 header on IP protocol 100) and runs
test_vectors on the result. The shim-only control messages (KEEPALIVE,
PROBE, ...) carry no inner GMTP packet and are skipped.

Usage: check-udp-vectors.py VECTORS_JSON OUTDIR TEST_VECTORS [EMULATOR...]
(TEST_VECTORS may be preceded by an emulator such as qemu-aarch64 when
cross-compiling: everything after OUTDIR is the command to run.)
Exit code 77 (ctest SKIP) when VECTORS_JSON does not exist.
"""
import json
import os
import struct
import subprocess
import sys

KEYS = ("version", "type", "hdrlen", "server_rtt", "pull", "relay", "sport",
        "dport", "seq", "transm_r", "flowname")
VAR_KEYS = ("nrelays", "ucc_type", "max_nclients", "rn_code", "mcst_port",
            "reporter_port", "nclients", "reset_code")


def ipv4_header(payload_len):
    hdr = bytearray(struct.pack("!BBHHHBBH4s4s", 0x45, 0, 20 + payload_len,
                                0, 0, 64, 100, 0, bytes([192, 0, 2, 1]),
                                bytes([192, 0, 2, 2])))
    s = sum(struct.unpack("!10H", hdr))
    while s >> 16:
        s = (s & 0xFFFF) + (s >> 16)
    hdr[10:12] = struct.pack("!H", ~s & 0xFFFF)
    return bytes(hdr)


def main(argv):
    if len(argv) < 4:
        print(__doc__)
        return 2
    path, outdir, cmd = argv[1], argv[2], argv[3:]
    if not os.path.exists(path):
        print("SKIP: %s not present (PR #125 not merged yet)" % path)
        return 77
    with open(path, encoding="utf-8") as f:
        doc = json.load(f)
    os.makedirs(outdir, exist_ok=True)
    files = []
    for i, v in enumerate(doc["vectors"]):
        g = v.get("gmtp")
        if not g:
            continue
        inner = bytes.fromhex(v["native_ip_payload_hex"])
        if not v["udp_payload_hex"].endswith(v["native_ip_payload_hex"]):
            print("FAIL %s: udp_payload does not end with the native packet" % v["name"])
            return 1
        fields = dict((k, g[k]) for k in KEYS)
        fields.update((k, g["variable"][k]) for k in VAR_KEYS if k in g["variable"])
        expect = " ".join("%s=%s" % (k, fields[k]) for k in fields)
        name = os.path.join(outdir, "%02d-%s.hex" % (i, v["name"].lower()))
        with open(name, "w", encoding="ascii") as out:
            out.write("# %s (from %s)\n" % (v["description"], os.path.basename(path)))
            out.write("# expect: %s\n" % expect)
            out.write("ip: %s\n" % ipv4_header(len(inner)).hex())
            out.write("gmtp: %s\n" % inner.hex())
        files.append(name)
    print("%d Profile 1 vectors written to %s" % (len(files), outdir), flush=True)
    return subprocess.call(cmd + files)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
