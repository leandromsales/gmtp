#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Analyse CCID benchmark artefacts and apply the default-election rule.

Issue #143, docs/spec/congestion-control-ccid.md §11.3, plus the
pre-registered GMTP-CRO election rule:

  Candidates: CCID-1, CCID-2, CCID-3, CCID-4 classic (not L4S).
  Safety gate (all required):
    * Jain index >= 0.9 vs CUBIC and vs BBR
    * no Holm-significant stall-ratio regression versus CCID-0
    * no relay collapse on slow / lying-reporter cells
    * clean CCID-0 fallback (negotiated CCID-0 when requested)
  Winner: lowest equal-weight pooled stall ratio (default: stall_200ms
  and stall_1s mean); p99 one-way delay is the tie-break.
  If no candidate passes, CCID-0 stays the default and the report
  says so.

Paired tests use common-random-number seeds: paired t-test plus
Wilcoxon signed-rank, Holm-Bonferroni corrected per scenario family.
"""
from __future__ import annotations

import argparse
import json
import math
import sys
from collections import defaultdict
from pathlib import Path
from typing import Any

try:
    import numpy as np
    from scipy import stats
except ImportError as exc:  # pragma: no cover
    sys.stderr.write(f"analyze.py requires numpy and scipy: {exc}\n")
    sys.exit(77)


CANDIDATES = ("ccid1", "ccid2", "ccid3", "ccid4_classic")
BASELINE = "ccid0"
JAIN_MIN = 0.9
ALPHA = 0.05


def _get(d: dict, *keys, default=None):
    cur = d
    for k in keys:
        if not isinstance(cur, dict) or k not in cur:
            return default
        cur = cur[k]
    return cur


def stall_ratio(rec: dict, which: str = "stall_200ms") -> float:
    s = rec.get(which) or {}
    if "ratio" in s and s["ratio"] is not None:
        return float(s["ratio"])
    return 0.0


def p99_delay_us(rec: dict) -> float:
    lat = rec.get("latency_us") or rec.get("glass_to_glass_us") or {}
    if "p99" in lat and lat["p99"] is not None:
        return float(lat["p99"])
    return float("nan")


def jain(values: list[float]) -> float:
    xs = [x for x in values if x is not None and x >= 0]
    if not xs:
        return float("nan")
    n = len(xs)
    s = sum(xs)
    s2 = sum(x * x for x in xs)
    if s2 <= 0:
        return float("nan")
    return (s * s) / (n * s2)


def holm_bonferroni(pvalues: list[tuple[str, float]], alpha: float = ALPHA):
    """Return dict name -> {p, p_adj, reject}."""
    items = [(n, p) for n, p in pvalues if p is not None and not math.isnan(p)]
    m = len(items)
    out = {n: {"p": p, "p_adj": p, "reject": False} for n, p in pvalues}
    if m == 0:
        return out
    order = sorted(items, key=lambda kv: kv[1])
    prev = 0.0
    for i, (name, p) in enumerate(order, start=1):
        adj = min(1.0, p * (m - i + 1))
        adj = max(adj, prev)
        prev = adj
        out[name] = {"p": p, "p_adj": adj, "reject": adj < alpha}
    return out


def paired_tests(a: list[float], b: list[float]) -> dict[str, float]:
    """Paired tests of b - a (positive means b is larger)."""
    xa = np.asarray(a, dtype=float)
    xb = np.asarray(b, dtype=float)
    mask = np.isfinite(xa) & np.isfinite(xb)
    xa, xb = xa[mask], xb[mask]
    n = int(xa.size)
    res = {"n": n, "t_stat": float("nan"), "t_p": float("nan"),
           "wilcoxon_stat": float("nan"), "wilcoxon_p": float("nan"),
           "mean_a": float("nan"), "mean_b": float("nan")}
    if n == 0:
        return res
    res["mean_a"] = float(np.mean(xa))
    res["mean_b"] = float(np.mean(xb))
    if n >= 2 and np.std(xb - xa) > 0:
        t = stats.ttest_rel(xb, xa)
        res["t_stat"] = float(t.statistic)
        res["t_p"] = float(t.pvalue)
    # Wilcoxon needs variability
    d = xb - xa
    if n >= 2 and np.any(d != 0):
        try:
            w = stats.wilcoxon(d, zero_method="wilcox", alternative="two-sided")
            res["wilcoxon_stat"] = float(w.statistic)
            res["wilcoxon_p"] = float(w.pvalue)
        except ValueError:
            pass
    return res


def load_index(path: Path) -> dict:
    return json.loads(path.read_text())


def collect_records(index: dict, root: Path) -> list[dict]:
    recs = []
    for item in index.get("runs", []):
        rec = dict(item)
        for key in ("recv", "send", "aggregate", "path"):
            p = item.get(key)
            if not p:
                continue
            fp = Path(p)
            if not fp.is_absolute():
                fp = root / fp
            if fp.is_file():
                try:
                    rec.update(json.loads(fp.read_text()))
                except (OSError, json.JSONDecodeError):
                    rec[f"{key}_load_error"] = str(fp)
        recs.append(rec)
    return recs


def _group(recs: list[dict], arm: str, cell: str, metric_fn) -> list[tuple[int, float]]:
    out = []
    for r in recs:
        if r.get("arm") != arm or r.get("cell") != cell:
            continue
        if r.get("skipped"):
            continue
        seed = int(r.get("seed", 0))
        out.append((seed, float(metric_fn(r))))
    out.sort()
    return out


def family_of(cell: str, rec: dict | None = None) -> str:
    if rec and rec.get("family"):
        return str(rec["family"])
    # prefix up to first underscore cluster, else the id
    if not cell:
        return "unknown"
    return cell.split("-")[0] if "-" in cell else cell


def analyse(recs: list[dict], jain_min: float = JAIN_MIN) -> dict:
    cells = sorted({r.get("cell") for r in recs if r.get("cell")})
    arms = sorted({r.get("arm") for r in recs if r.get("arm")})
    families: dict[str, list[str]] = defaultdict(list)
    for r in recs:
        if r.get("cell") and r["cell"] not in families[family_of(r["cell"], r)]:
            families[family_of(r["cell"], r)].append(r["cell"])

    per_cell = {}
    for cell in cells:
        per_cell[cell] = {"arms": {}}
        for arm in arms:
            rows = [r for r in recs if r.get("cell") == cell and r.get("arm") == arm
                    and not r.get("skipped")]
            if not rows:
                continue
            s200 = [stall_ratio(r, "stall_200ms") for r in rows]
            s1s = [stall_ratio(r, "stall_1s") for r in rows]
            p99 = [x for x in (p99_delay_us(r) for r in rows) if x == x]
            attain = [float(r.get("media_rate_attainment") or 0) for r in rows]
            jains_c = [float(r["jain_vs_cubic"]) for r in rows if r.get("jain_vs_cubic") is not None]
            jains_b = [float(r["jain_vs_bbr"]) for r in rows if r.get("jain_vs_bbr") is not None]
            collapse = any(r.get("relay_collapse") for r in rows)
            fallback_ok = all(
                (r.get("ccid_negotiated") == 0) or (r.get("arm") != BASELINE)
                for r in rows
            ) if arm == BASELINE else True
            if arm == BASELINE:
                fallback_ok = all(
                    r.get("ccid_negotiated") in (0, None) or int(r.get("ccid_negotiated", 0)) == 0
                    for r in rows
                    if r.get("ccid_requested", 0) == 0 or r.get("arm") == BASELINE
                )
            per_cell[cell]["arms"][arm] = {
                "n": len(rows),
                "stall_200ms_mean": float(np.nanmean(s200)) if s200 else float("nan"),
                "stall_1s_mean": float(np.nanmean(s1s)) if s1s else float("nan"),
                "p99_delay_us_mean": float(np.nanmean(p99)) if p99 else float("nan"),
                "attainment_mean": float(np.nanmean(attain)) if attain else float("nan"),
                "jain_vs_cubic_mean": float(np.nanmean(jains_c)) if jains_c else None,
                "jain_vs_bbr_mean": float(np.nanmean(jains_b)) if jains_b else None,
                "relay_collapse": collapse,
                "ccid0_fallback_ok": fallback_ok if arm == BASELINE else None,
            }

    # Paired tests vs CCID-0 for stall ratio, per family, Holm-corrected
    comparisons = []
    p_by_family: dict[str, list[tuple[str, float]]] = defaultdict(list)
    for fam, fam_cells in families.items():
        for cell in fam_cells:
            base = {seed: v for seed, v in _group(recs, BASELINE, cell,
                                                    lambda r: stall_ratio(r, "stall_200ms"))}
            for arm in CANDIDATES:
                other = {seed: v for seed, v in _group(recs, arm, cell,
                                                         lambda r: stall_ratio(r, "stall_200ms"))}
                seeds = sorted(set(base) & set(other))
                if not seeds:
                    continue
                a = [base[s] for s in seeds]
                b = [other[s] for s in seeds]
                test = paired_tests(a, b)
                key = f"{cell}:{arm}:stall_200ms"
                # regression = candidate stall significantly higher than CCID-0
                comparisons.append({"key": key, "family": fam, "cell": cell,
                                    "arm": arm, **test})
                p_by_family[fam].append((key, test["t_p"]))

    holm = {}
    for fam, plist in p_by_family.items():
        holm[fam] = holm_bonferroni(plist)

    # Election
    safety = {}
    for arm in CANDIDATES:
        reasons = []
        j_c, j_b = [], []
        collapse = False
        stall_reg = False
        for cell, info in per_cell.items():
            ainfo = info["arms"].get(arm) or {}
            if ainfo.get("jain_vs_cubic_mean") is not None:
                j_c.append(ainfo["jain_vs_cubic_mean"])
            if ainfo.get("jain_vs_bbr_mean") is not None:
                j_b.append(ainfo["jain_vs_bbr_mean"])
            if ainfo.get("relay_collapse"):
                collapse = True
        if j_c and (sum(j_c) / len(j_c)) < jain_min:
            reasons.append(f"Jain vs CUBIC {sum(j_c)/len(j_c):.3f} < {jain_min}")
        elif not j_c:
            reasons.append("no Jain-vs-CUBIC measurements")
        if j_b and (sum(j_b) / len(j_b)) < jain_min:
            reasons.append(f"Jain vs BBR {sum(j_b)/len(j_b):.3f} < {jain_min}")
        elif not j_b:
            reasons.append("no Jain-vs-BBR measurements")
        if collapse:
            reasons.append("relay collapse on a slow/lying-reporter cell")
        for fam, table in holm.items():
            for key, rec in table.items():
                if key.endswith(f":{arm}:stall_200ms") and rec.get("reject"):
                    # reject means mean_b (candidate) != mean_a; regression if mean_b > mean_a
                    cmp = next((c for c in comparisons if c["key"] == key), None)
                    if cmp and cmp.get("mean_b", 0) > cmp.get("mean_a", 0):
                        stall_reg = True
        if stall_reg:
            reasons.append("Holm-significant stall regression vs CCID-0")
        # CCID-0 fallback is a global gate
        fallback_ok = True
        for cell, info in per_cell.items():
            b = info["arms"].get(BASELINE)
            if b and b.get("ccid0_fallback_ok") is False:
                fallback_ok = False
        if not fallback_ok:
            reasons.append("CCID-0 fallback was not clean")
        safety[arm] = {
            "pass": not reasons,
            "reasons": reasons,
            "jain_vs_cubic": (sum(j_c) / len(j_c)) if j_c else None,
            "jain_vs_bbr": (sum(j_b) / len(j_b)) if j_b else None,
        }

    # Pooled stall (equal weight over cells that have the arm)
    pooled = {}
    for arm in (*CANDIDATES, BASELINE):
        s200, s1s, p99 = [], [], []
        for cell, info in per_cell.items():
            ainfo = info["arms"].get(arm)
            if not ainfo:
                continue
            if math.isfinite(ainfo["stall_200ms_mean"]):
                s200.append(ainfo["stall_200ms_mean"])
            if math.isfinite(ainfo["stall_1s_mean"]):
                s1s.append(ainfo["stall_1s_mean"])
            if math.isfinite(ainfo["p99_delay_us_mean"]):
                p99.append(ainfo["p99_delay_us_mean"])
        pooled_stall = None
        if s200 or s1s:
            acc = s200 + s1s
            pooled_stall = sum(acc) / len(acc)
        pooled[arm] = {
            "pooled_stall_ratio": pooled_stall,
            "p99_delay_us": (sum(p99) / len(p99)) if p99 else None,
        }

    passed = [a for a, s in safety.items() if s["pass"] and pooled[a]["pooled_stall_ratio"] is not None]
    winner = None
    stay_default = True
    if passed:
        passed.sort(key=lambda a: (
            pooled[a]["pooled_stall_ratio"],
            pooled[a]["p99_delay_us"] if pooled[a]["p99_delay_us"] is not None else math.inf,
        ))
        winner = passed[0]
        stay_default = False

    return {
        "candidates": list(CANDIDATES),
        "baseline": BASELINE,
        "jain_min": jain_min,
        "per_cell": per_cell,
        "comparisons": comparisons,
        "holm": holm,
        "safety": safety,
        "pooled": pooled,
        "winner": winner,
        "stay_default": stay_default,
        "verdict": (
            f"CCID-0 stays the default: no candidate passed the safety gate"
            if stay_default else
            f"{winner} elected as the default (lowest pooled stall ratio)"
        ),
    }


def render_report(result: dict) -> str:
    lines = [
        "# CCID default-election report",
        "",
        f"**Verdict:** {result['verdict']}",
        "",
        "## Safety gate",
        "",
        "| Arm | Pass | Jain vs CUBIC | Jain vs BBR | Reasons |",
        "| --- | :---: | ---: | ---: | --- |",
    ]
    for arm, s in result["safety"].items():
        jc = "n/a" if s["jain_vs_cubic"] is None else f"{s['jain_vs_cubic']:.3f}"
        jb = "n/a" if s["jain_vs_bbr"] is None else f"{s['jain_vs_bbr']:.3f}"
        lines.append(
            f"| `{arm}` | {'yes' if s['pass'] else 'no'} | {jc} | {jb} | "
            f"{'; '.join(s['reasons']) or '—'} |"
        )
    lines += ["", "## Pooled stall ratio", "",
              "| Arm | Pooled stall ratio | p99 delay (µs) |",
              "| --- | ---: | ---: |"]
    for arm, p in result["pooled"].items():
        sr = "n/a" if p["pooled_stall_ratio"] is None else f"{p['pooled_stall_ratio']:.4f}"
        d = "n/a" if p["p99_delay_us"] is None else f"{p['p99_delay_us']:.0f}"
        mark = " ← winner" if arm == result.get("winner") else ""
        lines.append(f"| `{arm}`{mark} | {sr} | {d} |")
    lines += ["", "If no candidate passes, CCID-0 remains registered and is",
              "the fallback and the default. This report does not close #143;",
              "the Saturday campaign fills the cells and a follow-up PR updates",
              "`docs/spec/congestion-control-ccid.md`."]
    return "\n".join(lines) + "\n"


def _synthetic(pass_election: bool) -> list[dict]:
    recs = []
    cells = ["C1", "friend_cubic", "friend_bbr", "fanout_slow"]
    arms = ["ccid0", "ccid1", "ccid2", "ccid3", "ccid4_classic"]
    for cell in cells:
        for arm in arms:
            for seed in range(10):
                base = 0.20 + 0.01 * (seed % 3)
                if pass_election and arm == "ccid1":
                    stall = max(0.0, base - 0.08)
                elif arm == "ccid0":
                    stall = base
                else:
                    stall = base + 0.01
                rec = {
                    "cell": cell,
                    "family": cell,
                    "arm": arm,
                    "seed": seed,
                    "stall_200ms": {"ratio": stall, "count": int(stall * 10), "duration_s": stall},
                    "stall_1s": {"ratio": stall * 0.5, "count": 0, "duration_s": stall * 0.5},
                    "latency_us": {"p99": 20000 + (0 if arm == "ccid1" else 1000)},
                    "media_rate_attainment": 0.9,
                    "ccid_requested": int(arm[-1]) if arm[-1].isdigit() else 4,
                    "ccid_negotiated": int(arm[-1]) if arm[-1].isdigit() else 4,
                    "jain_vs_cubic": 0.95 if pass_election or arm == "ccid0" else 0.7,
                    "jain_vs_bbr": 0.95 if pass_election or arm == "ccid0" else 0.7,
                    "relay_collapse": False,
                }
                if arm == "ccid0":
                    rec["ccid_requested"] = 0
                    rec["ccid_negotiated"] = 0
                recs.append(rec)
    return recs


def self_test() -> int:
    # Case 1: CCID-1 wins
    r1 = analyse(_synthetic(True))
    assert r1["winner"] == "ccid1", r1["verdict"]
    assert r1["stay_default"] is False
    assert r1["safety"]["ccid1"]["pass"] is True
    # Case 2: nobody passes Jain, CCID-0 stays
    r2 = analyse(_synthetic(False))
    assert r2["winner"] is None, r2
    assert r2["stay_default"] is True
    # Holm helper
    hb = holm_bonferroni([("a", 0.01), ("b", 0.04), ("c", 0.03)])
    assert hb["a"]["p_adj"] <= hb["b"]["p_adj"]
    # Jain of equals is 1
    assert abs(jain([1, 1, 1]) - 1.0) < 1e-9
    print("analyze.py self-test: ok")
    return 0


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--index", type=Path, help="run index.json")
    ap.add_argument("--out-dir", type=Path, help="write report.md and election.json here")
    ap.add_argument("--jain-min", type=float, default=JAIN_MIN)
    ap.add_argument("--self-test", action="store_true")
    args = ap.parse_args(argv)
    if args.self_test:
        return self_test()
    if not args.index:
        ap.error("--index is required (or pass --self-test)")
    index = load_index(args.index)
    root = args.index.parent
    recs = collect_records(index, root)
    # index rows already have metrics if inline
    if not recs:
        recs = index.get("records", [])
    result = analyse(recs, jain_min=args.jain_min)
    text = render_report(result)
    out_dir = args.out_dir or root
    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "election.json").write_text(json.dumps(result, indent=2, default=str) + "\n")
    (out_dir / "report.md").write_text(text)
    sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
