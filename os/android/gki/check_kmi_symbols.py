#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Check which kernel symbols GMTP needs are usable by a vendor module on
Android Generic Kernel Image (GKI) branches (issue #87).

For every Android Common Kernel (ACK) branch it
  1. downloads every KMI symbol list and parses it like AOSP Kleaf's
     abi/flatten_symbol_list.py (configparser, sections ending in
     "symbol_list" or "whitelist");
  2. for symbols that are not on any list, downloads kernel source
     archives of the same commit and looks for EXPORT_SYMBOL*() to tell
     "needs a symbol-list addition" from "needs an ACK export patch".

Usage:
  check_kmi_symbols.py [options] [BRANCH[@COMMIT] ...]
Options:
  --symbols FILE      symbol list (default: kmi-required-symbols.txt beside this file)
  --exports           also classify symbols missing from the KMI (downloads source)
  --markdown          print Markdown tables (Appendix A of the study) instead of text
  --fail-on-missing   exit 1 if any symbol is missing from the KMI of any branch
  --simple-parser     cross-check: also parse with a whitespace-stripping parser and
                      report any difference from the configparser result
Default branches: android16-6.12 android17-6.18 android18-7.3
Exit status: 0 ok, 1 symbols missing (with --fail-on-missing), 2 usage or network error.
Needs only Python 3.8+ and network access to android.googlesource.com.
"""
import argparse
import base64
import configparser
import io
import json
import os
import re
import sys
import tarfile
import time
import urllib.error
import urllib.request

BASE = "https://android.googlesource.com/kernel/common/+"
DEFAULT_BRANCHES = ["android16-6.12", "android17-6.18", "android18-7.3"]
SOURCE_DIRS = ["net", "lib", "kernel", "mm", "crypto", "security", "fs", "arch/arm64"]
EXPORT_RE = re.compile(
    r"\bEXPORT_(?:SYMBOL(?:_GPL|_NS|_NS_GPL|_NOKASAN|_GPL_FUTURE)?|IPV6_MOD(?:_GPL)?|PER_CPU_SYMBOL(?:_GPL)?)"
    r"\s*\(\s*([A-Za-z_][A-Za-z0-9_]*)"
)


def fetch(url, retries=3):
    last = None
    for attempt in range(retries + 1):
        try:
            with urllib.request.urlopen(url, timeout=120) as r:
                return r.read()
        except urllib.error.HTTPError as e:
            last = e
            if e.code < 500 and e.code != 429:
                raise
        except (urllib.error.URLError, TimeoutError) as e:
            last = e
        time.sleep(2 * (attempt + 1))
    raise last


def gitiles_json(path):
    raw = fetch(f"{BASE}/{path}?format=JSON").decode()
    return json.loads(raw.split("\n", 1)[1])  # strip the ")]}'" prefix line


def gitiles_text(path):
    return base64.b64decode(fetch(f"{BASE}/{path}?format=TEXT")).decode(errors="replace")


def read_required(path):
    out = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            if line:
                out.append(line)
    return out


def parse_symbol_list(text):
    """Parse a KMI symbol list exactly like Kleaf's flatten_symbol_list.py."""
    cp = configparser.ConfigParser(allow_no_value=True, strict=False)
    cp.optionxform = str
    try:
        cp.read_file(io.StringIO(text))
    except configparser.Error:
        # Kleaf's parser would fail on this file too (an indented entry after an
        # unindented one); fall back to the whitespace-stripping parser.
        return parse_symbol_list_simple(text)
    syms = set()
    for section in (s for s in cp.sections() if s.endswith(("whitelist", "symbol_list"))):
        syms.update(cp[section])
    return syms


def parse_symbol_list_simple(text):
    """Independent parser: strip whitespace, skip comments and [section] headers
    (the first token of every other line is a symbol)."""
    syms = set()
    in_list = False
    for line in text.splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("[") and line.endswith("]"):
            in_list = line[1:-1].endswith(("whitelist", "symbol_list"))
            continue
        if in_list:
            syms.add(line.split()[0])
    return syms


def resolve(branch_spec):
    branch, _, commit = branch_spec.partition("@")
    if not commit:
        commit = gitiles_json(f"refs/heads/{branch}")["commit"]
    return branch, commit


def list_symbol_files(commit):
    """Return (directory, [file names]) of the KMI symbol lists at this commit."""
    try:
        entries = gitiles_json(f"{commit}/gki/aarch64/symbols/")["entries"]
        return "gki/aarch64/symbols", [e["name"] for e in entries if e["type"] == "blob"]
    except urllib.error.HTTPError as e:
        if e.code != 404:
            raise
    # android14-6.1 and android15-6.6 keep the lists in android/abi_gki_aarch64*
    entries = gitiles_json(f"{commit}/android/")["entries"]
    names = [
        e["name"]
        for e in entries
        if e["type"] == "blob"
        and e["name"].startswith("abi_gki_aarch64")
        and not e["name"].endswith((".stg", ".xml", ".allowed_breaks", ".report"))
        and "type_visibility" not in e["name"]
    ]
    return "android", names


def load_lists(commit, simple_check):
    directory, names = list_symbol_files(commit)
    lists = {}
    diffs = []
    for n in names:
        text = gitiles_text(f"{commit}/{directory}/{n}")
        syms = parse_symbol_list(text)
        if simple_check:
            other = parse_symbol_list_simple(text)
            if other != syms:
                diffs.append((n, sorted(other ^ syms)))
        lists[n] = syms
    return directory, lists, diffs


def find_exports(commit, wanted):
    """Map symbol -> export kind, searched in SOURCE_DIRS at this commit."""
    found = {}
    for d in SOURCE_DIRS:
        data = fetch(f"{BASE}archive/{commit}/{d}.tar.gz")
        with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as tf:
            for m in tf:
                if not (m.isfile() and m.name.endswith((".c", ".S"))):
                    continue
                text = tf.extractfile(m).read().decode(errors="replace")
                for mt in EXPORT_RE.finditer(text):
                    sym = mt.group(1)
                    if sym in wanted:
                        kind = mt.group(0).split("(")[0].strip()
                        found.setdefault(sym, set()).add(kind)
    return found


def classify_export(kinds):
    if not kinds:
        return "not exported"
    plain = {k for k in kinds if not k.startswith("EXPORT_IPV6_MOD")}
    if plain:
        return "exported (GPL only)" if all("GPL" in k for k in plain) else "exported"
    return "exported only by EXPORT_IPV6_MOD"


def short(names, limit=3):
    names = sorted(n.replace("abi_gki_aarch64_", "") for n in names)
    if len(names) <= limit:
        return ", ".join(f"`{n}`" for n in names)
    return f"{len(names)} lists, e.g. " + ", ".join(f"`{n}`" for n in names[:2])


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("branches", nargs="*", metavar="BRANCH[@COMMIT]")
    ap.add_argument("--symbols", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "kmi-required-symbols.txt"))
    ap.add_argument("--exports", action="store_true")
    ap.add_argument("--markdown", action="store_true")
    ap.add_argument("--fail-on-missing", action="store_true")
    ap.add_argument("--simple-parser", action="store_true")
    args = ap.parse_args(argv)

    results = {}  # branch -> (commit, nlists, {symbol: (lists, export class)})
    any_missing = False
    parser_diffs = []
    try:
        required = read_required(args.symbols)
        for spec in args.branches or DEFAULT_BRANCHES:
            branch, commit = resolve(spec)
            _, lists, diffs = load_lists(commit, args.simple_parser)
            parser_diffs += [(branch, n, d) for n, d in diffs]
            on = {s: sorted(n for n, syms in lists.items() if s in syms) for s in required}
            missing = [s for s in required if not on[s]]
            exp = {}
            if args.exports and missing:
                found = find_exports(commit, set(missing))
                exp = {s: classify_export(found.get(s)) for s in missing}
            results[branch] = (commit, len(lists), {s: (on[s], exp.get(s, "")) for s in required})
            any_missing = any_missing or bool(missing)
    except (urllib.error.URLError, OSError, ValueError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 2

    if args.markdown:
        print_markdown(required, results, args.exports)
    else:
        print_text(required, results, args.exports)
    for branch, n, d in parser_diffs:
        print(f"PARSER DIFFERENCE {branch} {n}: {d}", file=sys.stderr)
    return 1 if (args.fail_on_missing and any_missing) else 0


def print_text(required, results, with_exports):
    for branch, (commit, nlists, per) in results.items():
        print(f"# {branch} at {commit} ({nlists} symbol lists)")
        missing = 0
        for s in required:
            lists, exp = per[s]
            if lists:
                print(f"present {s} [{','.join(lists)}]")
            else:
                missing += 1
                print(f"MISSING {s}" + (f" ({exp})" if exp else ""))
        print(f"# {branch}: {len(required) - missing} present, {missing} missing")
        if with_exports:
            cats = {}
            for s in required:
                if not per[s][0]:
                    cats.setdefault(per[s][1], []).append(s)
            for c, v in sorted(cats.items()):
                print(f"#   {c}: {len(v)}")


def print_markdown(required, results, with_exports):
    branches = list(results)
    print("| Branch | Commit | Symbol lists | Symbols on the KMI | Missing |" + (" Missing, exported (needs a symbol-list addition) | Missing, not usable (not exported, or exported only by `EXPORT_IPV6_MOD`; needs an ACK patch) |" if with_exports else ""))
    print("| --- | --- | --- | --- | --- |" + (" --- | --- |" if with_exports else ""))
    for b in branches:
        commit, nlists, per = results[b]
        miss = [s for s in required if not per[s][0]]
        row = f"| {b} | `{commit[:12]}` | {nlists} | {len(required) - len(miss)} | **{len(miss)}** |"
        if with_exports:
            exp = sum(1 for s in miss if per[s][1].startswith("exported") and "IPV6" not in per[s][1])
            row += f" {exp} | {sum(1 for s in miss if not (per[s][1].startswith('exported') and 'IPV6' not in per[s][1]))} |"
        print(row)
    print()
    print("| Symbol | " + " | ".join(branches) + " |")
    print("| --- | " + " | ".join("---" for _ in branches) + " |")
    for s in required:
        cells = []
        for b in branches:
            lists, exp = results[b][2][s]
            if lists:
                cells.append("yes (" + short(lists) + ")")
            else:
                cells.append("**no**" + (f" ({exp})" if exp else ""))
        print(f"| `{s}` | " + " | ".join(cells) + " |")


if __name__ == "__main__":
    sys.exit(main())
