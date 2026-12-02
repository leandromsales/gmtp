#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Heuristic lineage scan used by docs/decisions/licensing.md (issue #92).

For every C source/header under gmtp/ it reports how many "significant" lines
also appear (after renaming dccp->gmtp, ccid3/tfrc->mcc) anywhere in the
archived Linux 5.4.21 net/dccp tree and its headers. It is a screening tool
for relicensing risk, not proof of copying or of independent creation.

Usage (from the repository root):
    python3 docs/decisions/licensing-lineage-scan.py [--markdown]

Significant line = at least 14 characters after whitespace normalisation, not
an #include, not a comment line. Lines are compared as exact normalised text.
The control column counts lines that exist in Linux net/ipv4 TCP sources but not
in net/dccp; it should stay near zero if the heuristic has a low false-positive
rate for generic kernel idioms.
"""
import os
import re
import sys
from collections import defaultdict

ROOT = os.getcwd()
LINUX = os.path.join(ROOT, "linux/host/old/linux-5.4.21")
GMTP = os.path.join(ROOT, "gmtp")


def norm(line):
    line = line.strip().lower()
    line = re.sub(r"dccp", "gmtp", line)
    line = re.sub(r"ccid3", "mcc", line)
    line = re.sub(r"tfrc", "mcc", line)
    return re.sub(r"\s+", " ", line)


def sig_lines(path):
    out = []
    with open(path, errors="ignore") as fh:
        for raw in fh:
            n = norm(raw)
            if len(n) < 14:
                continue
            if n.startswith(("#include", "*", "/*", "//")):
                continue
            out.append(n)
    return out


def corpus(paths):
    s = set()
    for p in paths:
        if os.path.isdir(p):
            for dp, _, fs in os.walk(p):
                for f in fs:
                    if f.endswith((".c", ".h")):
                        s.update(sig_lines(os.path.join(dp, f)))
        elif os.path.exists(p):
            s.update(sig_lines(p))
    return s


def group(rel):
    if "/mcc/" in rel or rel.endswith("mcc.h"):
        return "G1 mcc/ (TFRC/CCID3 lineage)"
    if "/gmtp-inter/" in rel:
        return "G4 gmtp-inter/ (relay, UCC)"
    if "/hash/" in rel or "hash" in os.path.basename(rel):
        return "G5 hash tables"
    return "G2 socket core (input/output/timer/minisocks/sockopt/ipv4/proto/gmtp.h/compat)"


def spdx(path):
    with open(path, errors="ignore") as fh:
        for _ in range(5):
            m = re.search(r"SPDX-License-Identifier:\s*([^*\n]+?)\s*(\*/)?\s*$", fh.readline())
            if m:
                return m.group(1).strip()
    return "none"


def main():
    markdown = "--markdown" in sys.argv
    if not os.path.isdir(LINUX):
        sys.exit("run from the repository root; missing " + LINUX)
    dccp = corpus([os.path.join(LINUX, "net/dccp"),
                   os.path.join(LINUX, "include/uapi/linux/dccp.h"),
                   os.path.join(LINUX, "include/linux/dccp.h")])
    tcp = corpus([os.path.join(LINUX, "net/ipv4", f) for f in
                  ("tcp_input.c", "tcp_ipv4.c", "tcp_minisocks.c", "tcp_output.c",
                   "tcp_timer.c", "tcp.c", "inet_connection_sock.c",
                   "inet_hashtables.c", "inet_timewait_sock.c")])
    files = []
    for dp, _, fs in os.walk(os.path.join(GMTP, "common/net/gmtp")):
        files += [os.path.join(dp, f) for f in fs if f.endswith((".c", ".h"))]
    for f in ("gmtp.h", "ipv4.c", "proto.c"):  # host-only files; the rest of host/ symlinks common/
        files.append(os.path.join(GMTP, "host/net/gmtp", f))
    rows, agg = [], defaultdict(lambda: [0, 0, 0, 0])
    for p in sorted(files):
        rel = os.path.relpath(p, GMTP)
        ls = sig_lines(p)
        if not ls:
            continue
        d = sum(1 for l in ls if l in dccp)
        t = sum(1 for l in ls if l in tcp and l not in dccp)
        loc = sum(1 for _ in open(p, errors="ignore"))
        rows.append((rel, loc, len(ls), d, t, spdx(p)))
        a = agg[group(rel)]
        a[0] += 1; a[1] += loc; a[2] += len(ls); a[3] += d
    if markdown:
        print("| File | LoC | Sig. lines | DCCP-like | TCP-only control | SPDX tag |")
        print("| --- | ---: | ---: | ---: | ---: | --- |")
        for r in rows:
            print(f"| `{r[0]}` | {r[1]} | {r[2]} | {r[3] * 100 // r[2]}% | {r[4] * 100 // r[2]}% | {r[5]} |")
        print()
        print("| Group | Files | LoC | Sig. lines | DCCP-like |")
        print("| --- | ---: | ---: | ---: | ---: |")
        for k, v in sorted(agg.items()):
            print(f"| {k} | {v[0]} | {v[1]} | {v[2]} | {v[3] * 100 // v[2]}% |")
        tot = [sum(v[i] for v in agg.values()) for i in range(4)]
        print(f"| **Total** | {tot[0]} | {tot[1]} | {tot[2]} | {tot[3] * 100 // tot[2]}% |")
    else:
        for r in rows:
            print(f"{r[0]:52s} loc={r[1]:5d} sig={r[2]:4d} dccp={r[3] * 100 // r[2]:3d}% ctrl={r[4] * 100 // r[2]:3d}% spdx={r[5]}")
        for k, v in sorted(agg.items()):
            print(f"{k}: files={v[0]} loc={v[1]} sig={v[2]} dccp={v[3] * 100 // v[2]}%")


if __name__ == "__main__":
    main()
