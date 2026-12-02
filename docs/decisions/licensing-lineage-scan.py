#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Lineage screening scan used by docs/decisions/licensing.md (issue #92).

What it measures
----------------
For every regular C source/header under gmtp/ it counts the *significant
lines* (see below) that also occur, after renaming, in a reference corpus:

  raw     share of significant lines found anywhere in Linux net/dccp
          (plus include/{uapi/,}linux/dccp.h) after renaming dccp->gmtp,
          ccid3->mcc, tfrc->mcc.
  unique  share found in net/dccp but NOT in the generic-kernel corpus
          (all of net/ipv4, net/sctp and net/tipc). This removes idioms that
          any Linux networking code shares.
  sctp    noise floor: share of the file's lines found in net/sctp, a
  tipc    transport unrelated to GMTP (same for net/tipc). A "raw" value
          close to these is indistinguishable from generic kernel style.

A significant line is a line of at least 14 characters after lower-casing and
whitespace collapsing that is not a comment line (starts with /*, * or //) and
not a preprocessor structure line (#include, #if/#ifdef/#ifndef/#else/#elif/
#endif, or a value-less #define such as an include guard). Lines are compared
as exact normalised text. This is a screening heuristic: it shows where
relicensing is risky and where it is not distinguishable from noise; it does
not prove copying or independent creation, and it cannot see renamed
identifiers or reordered code beyond the three renames above.

Percentages are rounded to one decimal (round half up).

Files without regular-file status (symlinks, e.g. gmtp/host/net/gmtp/input.c
-> common) are skipped, which is how host-only files are derived. Files with
zero significant lines stay in the table (percentages n/a) and are also named
on stderr.

Usage (any directory):
    python3 docs/decisions/licensing-lineage-scan.py [--root REPO]
        [--linux-tree DIR] [--markdown] [--include-ns3] [--patch-headers]
        [--gst-upstream DIR [--gst-rev REV]]

--gst-upstream DIR compares gst/ plugin sources (app/gstreamer/gst-plugin-gmtp/
src/gstgmtp*.c) with the upstream gst-plugins-bad gst/dccp/gstdccp*.c files
saved in DIR (for example fetched from tag 1.4.0 of
https://gitlab.freedesktop.org/gstreamer/gst-plugins-bad); --gst-rev REV also
compares the files as they were in git revision REV (e.g. b4f9ea266).
"""
import argparse
import os
import re
import subprocess
import sys
from collections import defaultdict
from decimal import ROUND_HALF_UP, Decimal
from pathlib import Path

RENAMES = (("dccp", "gmtp"), ("ccid3", "mcc"), ("tfrc", "mcc"))
GUARD = re.compile(r"^#\s*(include|if|ifdef|ifndef|else|elif|endif)\b|^#\s*define\s+\w+\s*$")


def norm(line):
    line = line.strip().lower()
    for a, b in RENAMES:
        line = line.replace(a, b)
    return re.sub(r"\s+", " ", line)


def sig_lines(text):
    out = []
    for raw in text.splitlines():
        n = norm(raw)
        if len(n) < 14 or n.startswith(("/*", "*", "//")) or GUARD.match(n):
            continue
        out.append(n)
    return out


def read(path):
    with open(path, errors="ignore") as fh:
        return fh.read()


def corpus(paths):
    s = set()
    for p in paths:
        p = Path(p)
        if p.is_dir():
            for f in sorted(p.rglob("*")):
                if f.suffix in (".c", ".h") and f.is_file():
                    s.update(sig_lines(read(f)))
        elif p.is_file():
            s.update(sig_lines(read(p)))
    return s


def pct(n, d):
    if not d:
        return "n/a"
    return str((Decimal(n * 100) / Decimal(d)).quantize(Decimal("0.1"), rounding=ROUND_HALF_UP)) + "%"


def spdx(text):
    for line in text.splitlines()[:5]:
        m = re.search(r"SPDX-License-Identifier:\s*(.+?)\s*(\*/)?\s*$", line)
        if m:
            return m.group(1).strip()
    return "none"


def group(rel):
    if "/mcc/" in rel or rel.endswith("mcc.h"):
        return "G1 mcc/ (TFRC/CCID3 lineage)"
    if "/gmtp-inter/" in rel:
        return "G4 gmtp-inter/ (relay, UCC)"
    if "/hash/" in rel or "hash" in os.path.basename(rel):
        return "G5 hash tables"
    return "G2 socket core"


class Ref:
    """Reference corpora."""

    def __init__(self, linux):
        L = Path(linux)
        self.dccp = corpus([L / "net/dccp", L / "include/uapi/linux/dccp.h", L / "include/linux/dccp.h"])
        self.sctp = corpus([L / "net/sctp"])
        self.tipc = corpus([L / "net/tipc"])
        self.generic = corpus([L / "net/ipv4"]) | self.sctp | self.tipc

    def score(self, lines):
        raw = sum(1 for l in lines if l in self.dccp)
        uniq = sum(1 for l in lines if l in self.dccp and l not in self.generic)
        sc = sum(1 for l in lines if l in self.sctp)
        tp = sum(1 for l in lines if l in self.tipc)
        return raw, uniq, sc, tp


def regular_files(base):
    out = []
    for dp, _, fs in os.walk(base):
        for f in fs:
            p = os.path.join(dp, f)
            if f.endswith((".c", ".h")) and os.path.isfile(p) and not os.path.islink(p):
                out.append(p)
    return sorted(out)


def table(headers, rows, md):
    if md:
        print("| " + " | ".join(headers) + " |")
        print("| " + " | ".join("---" if i == 0 else "---:" for i in range(len(headers))) + " |")
        for r in rows:
            print("| " + " | ".join(str(c) for c in r) + " |")
    else:
        for r in rows:
            print("  ".join(str(c) for c in r))
    print()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--root", default=str(Path(__file__).resolve().parents[2]), help="repository root")
    ap.add_argument("--linux-tree", help="archived Linux tree (default: ROOT/linux/host/old/linux-5.4.21)")
    ap.add_argument("--markdown", action="store_true")
    ap.add_argument("--include-ns3", action="store_true", help="also list gmtp/ns3 regular files (excluded from totals)")
    ap.add_argument("--patch-headers", action="store_true", help="also scan linux/patches/*/include/**/gmtp.h")
    ap.add_argument("--gst-upstream", help="directory with upstream gst/dccp/gstdccp*.c files")
    ap.add_argument("--gst-rev", help="git revision to compare the plugin files at (needs --gst-upstream)")
    a = ap.parse_args()
    root = Path(a.root).resolve()
    linux = Path(a.linux_tree) if a.linux_tree else root / "linux/host/old/linux-5.4.21"
    for need in (root / "gmtp", linux / "net/dccp", linux / "net/sctp", linux / "net/tipc", linux / "net/ipv4"):
        if not need.is_dir():
            sys.exit(f"missing directory: {need}")
    ref = Ref(linux)
    md = a.markdown

    def scan(paths):
        rows, skipped = [], []
        for p in paths:
            text = read(p)
            ls = sig_lines(text)
            rel = os.path.relpath(p, root / "gmtp")
            if not ls:
                skipped.append(rel)
            rows.append((rel, sum(1 for _ in text.splitlines()), len(ls), ref.score(ls), spdx(text)))
        for s in skipped:
            print(f"warning: no significant lines (listed with n/a, excluded from percentages): {s}", file=sys.stderr)
        return rows

    files = regular_files(root / "gmtp/common") + regular_files(root / "gmtp/host")
    main_rows = scan(files)
    print(f"Scanned {len(main_rows)} regular C source/header files (gmtp/common + gmtp/host; symlinks and gmtp/ns3 excluded).\n")
    hdr = ["File", "LoC", "Sig. lines", "DCCP raw", "DCCP-unique", "sctp floor", "tipc floor", "SPDX tag"]
    fmt = lambda r: (f"`{r[0]}`" if md else r[0], r[1], r[2], pct(r[3][0], r[2]), pct(r[3][1], r[2]),
                     pct(r[3][2], r[2]), pct(r[3][3], r[2]), r[4])
    table(hdr, [fmt(r) for r in main_rows], md)

    agg = defaultdict(lambda: [0, 0, 0, 0, 0, 0, 0])
    for r in main_rows:
        g = agg[group(r[0])]
        g[0] += 1; g[1] += r[1]; g[2] += r[2]
        for i in range(4):
            g[3 + i] += r[3][i]
    grows, tot = [], [0] * 7
    for k, v in sorted(agg.items()):
        grows.append((k, v[0], v[1], v[2], pct(v[3], v[2]), pct(v[4], v[2]), pct(v[5], v[2]), pct(v[6], v[2])))
        tot = [x + y for x, y in zip(tot, v)]
    grows.append(("**Total**" if md else "Total", tot[0], tot[1], tot[2], pct(tot[3], tot[2]),
                  pct(tot[4], tot[2]), pct(tot[5], tot[2]), pct(tot[6], tot[2])))
    table(["Group", "Files", "LoC", "Sig. lines", "DCCP raw", "DCCP-unique", "sctp floor", "tipc floor"], grows, md)
    counts = defaultdict(int)
    for r in main_rows:
        counts[r[4] if r[4] != "none" else "none"] += 1
    print("SPDX tally: " + ", ".join(f"{k}: {v}" for k, v in sorted(counts.items())) + "\n")

    if a.include_ns3:
        rows = scan(regular_files(root / "gmtp/ns3"))
        print("ns3 copies (regular files only, excluded from totals):")
        table(hdr, [fmt(r) for r in rows], md)

    if a.patch_headers:
        ph = []
        for p in sorted((root / "linux/patches").glob("*/include/**/gmtp.h")):
            text = read(p)
            ls = sig_lines(text)
            ph.append((os.path.relpath(p, root), sum(1 for _ in text.splitlines()), len(ls), ref.score(ls), spdx(text)))
        print("Registration headers under linux/patches (kernel-side, outside gmtp/):")
        table(["File", "LoC", "Sig. lines", "DCCP raw", "DCCP-unique", "sctp floor", "tipc floor", "SPDX tag"],
              [(f"`{r[0]}`" if md else r[0], r[1], r[2], pct(r[3][0], r[2]), pct(r[3][1], r[2]),
                pct(r[3][2], r[2]), pct(r[3][3], r[2]), r[4]) for r in ph], md)

    if a.gst_upstream:
        up_dir = Path(a.gst_upstream)
        src = root / "app/gstreamer/gst-plugin-gmtp/src"
        rows = []
        for f in ("gstgmtp.c", "gstgmtpclientsrc.c", "gstgmtpclientsink.c", "gstgmtpserversrc.c", "gstgmtpserversink.c"):
            upf = up_dir / f.replace("gmtp", "dccp")
            if not upf.is_file():
                print(f"warning: missing upstream file {upf}", file=sys.stderr)
                continue
            upset = set(sig_lines(read(upf)))
            versions = [("HEAD", read(src / f))]
            if a.gst_rev:
                rel = os.path.relpath(src / f, root)
                versions.insert(0, (a.gst_rev, subprocess.run(["git", "-C", str(root), "show", f"{a.gst_rev}:{rel}"],
                                                              capture_output=True, text=True, check=True).stdout))
            for tag, text in versions:
                ls = sig_lines(text)
                m = sum(1 for l in ls if l in upset)
                rows.append((f"`{f}`" if md else f, tag, len(ls), m, pct(m, len(ls))))
        print("GStreamer plugin vs upstream gst-plugins-bad gst/dccp (lines matching after dccp->gmtp rename):")
        table(["File", "Revision", "Sig. lines", "Matching", "Share"], rows, md)


if __name__ == "__main__":
    main()
