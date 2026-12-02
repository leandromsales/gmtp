#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Count RT-relevant constructs in the GMTP kernel sources at a git revision
(issue #73, docs/platforms/linux-rt.md section 2).

Why not plain `git grep`: (1) `git grep` also matches text inside comments, and
the GMTP sources contain commented-out code; (2) most files under gmtp/host are
symlinks (git mode 120000) into gmtp/common, and `git grep` reads the link
text, not the target, so a symlink must be skipped and its target counted once.
This tool reads every regular file (*.c, *.h) of the given paths at REV with
`git show`, blanks comments, and counts the lines that still match.

Usage: count-live.py [--list] [--rev REV] [PATH ...]
  default REV 1b37d38fa, default PATHS gmtp/common gmtp/host
Run from inside the repository. --list prints every matching file:line.
"""
import argparse
import re
import subprocess
import sys

PATTERNS = [
    ("preempt_disable", r"\bpreempt_disable\b"),
    ("local_irq_save / local_irq_disable", r"\blocal_irq_(?:save|disable)\b"),
    ("raw_spin_lock", r"\braw_spin_lock"),
    ("spin_lock( / spin_lock_irqsave", r"\bspin_lock\s*\(|\bspin_lock_irqsave\b"),
    ("spin_lock_bh", r"\bspin_lock_bh\b"),
    ("bh_lock_sock", r"\bbh_lock_sock\b"),
    ("lock_sock (substring, includes bh_lock_sock)", r"lock_sock"),
    ("local_bh_disable", r"\blocal_bh_disable\b"),
    ("GFP_ATOMIC", r"\bGFP_ATOMIC\b"),
    ("timer_setup", r"\btimer_setup\b"),
    ("hrtimer_*", r"\bhrtimer_\w*"),
    ("mod_timer", r"\bmod_timer\b"),
    ("sk_reset_timer", r"\bsk_reset_timer\b"),
    ("schedule_timeout", r"\bschedule_timeout\b"),
    ("msleep / mutex_lock", r"\bmsleep\b|\bmutex_lock\b"),
    ("rcu_read_lock", r"\brcu_read_lock\b"),
    ("nf_register_net_hook", r"\bnf_register_net_hook\b"),
    ("schedule_work", r"\bschedule_work\b"),
    ("per-CPU data", r"\bDEFINE_PER_CPU\b|\bthis_cpu_\w+|\bper_cpu\s*\(|\bget_cpu_var\b"),
]


def git(*args):
    return subprocess.run(["git", *args], check=True, capture_output=True).stdout


def strip_comments(src):
    src = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), src, flags=re.S)
    return re.sub(r"//[^\n]*", "", src)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--rev", default="1b37d38fa")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("paths", nargs="*", default=["gmtp/common", "gmtp/host"])
    a = ap.parse_args()
    tree = git("ls-tree", "-r", a.rev, "--", *a.paths).decode().splitlines()
    files, links = [], 0
    for line in tree:
        meta, path = line.split("\t", 1)
        mode = meta.split()[0]
        if mode == "120000":
            links += 1
        elif path.endswith((".c", ".h")):
            files.append(path)
    hits = {name: [] for name, _ in PATTERNS}
    for path in files:
        text = strip_comments(git("show", f"{a.rev}:{path}").decode(errors="replace"))
        for n, line in enumerate(text.split("\n"), 1):
            for name, rx in PATTERNS:
                if re.search(rx, line):
                    hits[name].append(f"{path}:{n}")
    print(f"# rev {a.rev}: {len(files)} regular .c/.h files read, {links} symlinks skipped (comments blanked)")
    for name, _ in PATTERNS:
        print(f"{len(hits[name]):4d}  {name}")
        if a.list:
            for h in hits[name]:
                print(f"        {h}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
