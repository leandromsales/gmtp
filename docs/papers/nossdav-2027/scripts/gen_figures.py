#!/usr/bin/env python3
"""Generate NOSSDAV 2027 Version B figures from ratified v0.3.0 summary-ci.csv.

Usage:
    python3 gen_figures.py --csv /path/to/summary-ci.csv --out ../figures
"""
import argparse
import csv
from pathlib import Path
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np


def load_summary(csv_path: Path):
    data = {}
    with csv_path.open("r", newline="") as f:
        for row in csv.DictReader(f):
            if not row["mean"]:
                continue
            key = (row["group"], row["metric"])
            data[key] = (
                int(row["n"]),
                float(row["mean"]),
                float(row["sd"]) if row["sd"] else 0.0,
                float(row["ci_lo"]) if row["ci_lo"] else float(row["mean"]),
                float(row["ci_hi"]) if row["ci_hi"] else float(row["mean"]),
            )
    return data


def style_axes():
    plt.rcParams.update({
        "font.family": "serif",
        "font.size": 8.5,
        "axes.labelsize": 8.5,
        "axes.titlesize": 9.0,
        "legend.fontsize": 7.5,
        "xtick.labelsize": 8.0,
        "ytick.labelsize": 8.0,
        "axes.grid": True,
        "grid.alpha": 0.3,
        "grid.linestyle": "--",
        "pdf.fonttype": 42,
        "ps.fonttype": 42,
    })


ARMS = [
    ("gmtp", "GMTP (coop)", "#1b7837", "o", "-"),
    ("nocoop", "GMTP (no-coop)", "#d95f02", "s", "--"),
    ("cubic", "TCP CUBIC", "#7570b3", "^", ":"),
]


def safe_log_yerr(means, sds, floor=0.5):
    lo = [min(sd, max(0.0, m - floor)) for m, sd in zip(means, sds)]
    hi = list(sds)
    return [lo, hi]


def plot_a2(data, out_dir: Path):
    levels = ["L0", "L1", "L2", "L3", "L4"]
    receivers = [10, 30, 70, 150, 310]
    x = np.arange(len(levels))

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(7.0, 2.55), constrained_layout=True)

    for arm_key, label, color, marker, ls in ARMS:
        means = [data[(f"a2-{lv}-{arm_key}", "goodput_kbps_mean")][1] for lv in levels]
        sds = [data[(f"a2-{lv}-{arm_key}", "goodput_kbps_mean")][2] for lv in levels]
        ax1.errorbar(
            x, means, yerr=sds, label=label, color=color, marker=marker,
            linestyle=ls, linewidth=1.6, markersize=5, capsize=2.5
        )
    ax1.set_xticks(x)
    ax1.set_xticklabels([f"{lv}\n({r})" for lv, r in zip(levels, receivers)])
    ax1.set_xlabel("Tree depth $L$ (total receivers)")
    ax1.set_ylabel("Goodput per receiver (kbit/s)")
    ax1.set_ylim(0, 2600)
    ax1.set_title("(a) Goodput scaling (A2)")
    ax1.legend(loc="lower left", frameon=True, framealpha=0.92)

    for arm_key, label, color, marker, ls in ARMS:
        means = [data[(f"a2-{lv}-{arm_key}", "delay_p95_ms_mean")][1] for lv in levels]
        sds = [data[(f"a2-{lv}-{arm_key}", "delay_p95_ms_mean")][2] for lv in levels]
        ax2.errorbar(
            x, means, yerr=safe_log_yerr(means, sds, floor=0.6), label=label, color=color,
            marker=marker, linestyle=ls, linewidth=1.6, markersize=5, capsize=2.5
        )
    ax2.set_xticks(x)
    ax2.set_xticklabels([f"{lv}\n({r})" for lv, r in zip(levels, receivers)])
    ax2.set_xlabel("Tree depth $L$ (total receivers)")
    ax2.set_ylabel("95th-percentile delay (ms)")
    ax2.set_yscale("log")
    ax2.set_ylim(0.5, 3500)
    ax2.set_title("(b) Tail delay scaling (A2)")
    ax2.legend(loc="upper left", frameon=True, framealpha=0.92)

    fig.savefig(out_dir / "fig-a2-scaling.pdf")
    plt.close(fig)


def plot_b1(data, out_dir: Path):
    ns = [20, 50, 100, 200]
    x = np.arange(len(ns))

    fig, (ax1, ax2) = plt.subplots(1, 2, figsize=(7.0, 2.55), constrained_layout=True)

    for arm_key, label, color, marker, ls in ARMS:
        means = [data[(f"b1-N{n}-S3-{arm_key}", "continuity_index_mean")][1] for n in ns]
        sds = [data[(f"b1-N{n}-S3-{arm_key}", "continuity_index_mean")][2] for n in ns]
        ax1.errorbar(
            x, means, yerr=sds, label=label, color=color, marker=marker,
            linestyle=ls, linewidth=1.6, markersize=5, capsize=2.5
        )
    ax1.set_xticks(x)
    ax1.set_xticklabels([str(n) for n in ns])
    ax1.set_xlabel("Receivers $N$ (GÉANT, $S=3$ servers)")
    ax1.set_ylabel("Continuity index (IC)")
    ax1.set_ylim(-0.05, 1.12)
    ax1.set_title("(a) Continuity index (B1)")
    ax1.legend(loc="center right", frameon=True, framealpha=0.92)

    for arm_key, label, color, marker, ls in ARMS:
        means = [data[(f"b1-N{n}-S3-{arm_key}", "ovh_bottleneck_ctrl_bytes_per_rx")][1] for n in ns]
        sds = [data[(f"b1-N{n}-S3-{arm_key}", "ovh_bottleneck_ctrl_bytes_per_rx")][2] for n in ns]
        ax2.errorbar(
            x, means, yerr=safe_log_yerr(means, sds, floor=2.5), label=label, color=color,
            marker=marker, linestyle=ls, linewidth=1.6, markersize=5, capsize=2.5
        )
    ax2.set_xticks(x)
    ax2.set_xticklabels([str(n) for n in ns])
    ax2.set_xlabel("Receivers $N$ (GÉANT, $S=3$ servers)")
    ax2.set_ylabel("Bottleneck control (bytes/rx)")
    ax2.set_yscale("log")
    ax2.set_ylim(2, 200000)
    ax2.set_title("(b) Bottleneck control overhead (B1)")
    ax2.legend(loc="center right", bbox_to_anchor=(0.98, 0.56), frameon=True, framealpha=0.92)

    fig.savefig(out_dir / "fig-b1-geant.pdf")
    plt.close(fig)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--csv", required=True, type=Path)
    ap.add_argument("--out", required=True, type=Path)
    args = ap.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    style_axes()
    data = load_summary(args.csv)
    plot_a2(data, args.out)
    plot_b1(data, args.out)
    print("Regenerated fig-a2-scaling.pdf and fig-b1-geant.pdf in", args.out)


if __name__ == "__main__":
    main()
