#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Fail when a Markdown page under the tracked docs folders or root docs/*.md is not in the mkdocs nav.

mkdocs only reports such pages at INFO level (see mkdocs.yml), so a new
platform page, decision record or specification could be built but never
reachable from the site. Run from the repository root.
"""
import pathlib
import sys

import yaml

CHECKED = ("platforms", "decisions", "architecture", "spec")
cfg = yaml.safe_load(open("mkdocs.yml", encoding="utf-8"))


def walk(node, out):
    if isinstance(node, str):
        out.add(node)
    elif isinstance(node, list):
        for item in node:
            walk(item, out)
    elif isinstance(node, dict):
        for value in node.values():
            walk(value, out)


nav = set()
walk(cfg.get("nav", []), nav)
excluded = {
    line.strip()
    for line in str(cfg.get("exclude_docs", "")).splitlines()
    if line.strip() and not line.strip().startswith("#")
}
orphans = []
for path in sorted(pathlib.Path("docs").glob("*.md")):
    rel = path.relative_to("docs").as_posix()
    if rel not in excluded and rel not in nav:
        orphans.append(rel)
for folder in CHECKED:
    folder_path = pathlib.Path("docs", folder)
    if not folder_path.exists():
        continue
    for path in sorted(folder_path.rglob("*.md")):
        rel = path.relative_to("docs").as_posix()
        if rel not in excluded and rel not in nav:
            orphans.append(rel)
if orphans:
    print("Pages missing from nav in mkdocs.yml:")
    for rel in orphans:
        print(f"  {rel}")
    sys.exit(1)
print("nav check: all non-excluded root docs/*.md and pages under", ", ".join(f"docs/{f}" for f in CHECKED), "are in the nav")
