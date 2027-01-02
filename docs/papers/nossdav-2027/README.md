# NOSSDAV 2027 Submission — Version B (On-Path Relay Cooperation)

## Venue & CFP Compliance
- **Venue:** 37th ACM NOSSDAV 2027 (April 2, 2027, Ghent, Belgium)
- **Submission Deadline:** January 11, 2027 (AoE) — HotCRP: https://nossdav27.hotcrp.com/
- **Format:** ACM `sigconf` double-column, double-blind anonymous review (`\documentclass[sigconf,anonymous,review]{acmart}`)
- **Page Limit:** Up to **6 printed pages** + **1 page solely for references**

## Scope (Version B)
This manuscript evaluates **in-kernel on-path relay cooperation** in GMTP using **only ratified v0.3.0 campaign data** (480 ns-3 DCE trials across A1, A2, B1, W-A + 100 real-kernel QEMU/KVM trials in W-VM + controlled 30-trial/condition post-fix stress reproduction).
It makes **no claims regarding adaptive congestion control or pluggable CCIDs** (explicitly states the static 100 Mbit/s unicast rate cap, $\Delta = 0$).

## Data Provenance (Internal — omitted from `main.tex` for double-blind review)
- Primary ratified ledger: `bot-gmtp/docs/paper1/campaign/PROVENANCE.md` (ratified 2026-11-22)
- Summary statistics & CIs: `bot-gmtp/docs/paper1/campaign/summary-ci.csv` and `campaign-analysis.md`
- Regenerate figures locally:
  ```bash
  python3 scripts/gen_figures.py \
    --csv /path/to/summary-ci.csv \
    --out figures
  ```

## Building
Do **not** compile LaTeX manually on the bot box; let repository CI or LaTeX Workshop compile `main.tex`.

## Camera-Ready Metadata (Omitted from `main.tex` for Double-Blind Review)
- **Author:** Leandro Melo de Sales (Universidade Federal de Alagoas — UFAL)
- **W-VM Post-Fix Verification (2027-01-02):** Completed 200-trial AWS Scenario C post-fix campaign (`100 C-r2M` + `100 C-r50k`, `m7i.2xlarge` Spot in `us-east-1b`, `NestedVirtualization=enabled`; 200/200 clean, 0 loss, `IC=1.0000`, `1.0` server conn; Fisher exact $p = 5.1\times 10^{-5}$ vs. pre-fix). Verified 6,416/6,416 SHA-256 hashes against `manifest/manifest.zip` in `s3://bot-gmtp-957069781364/workspace/wvm-c-100/20270102/`. Results incorporated into Section 4.5 alongside the 30-trial/condition burst-join stress reproduction.

## Pre-Upload Checklist (HotCRP)
1. Verify compiled page count from CI / LaTeX Workshop PDF (must be $\le 6$ pages body + $\le 1$ page references).
2. Confirm final paper title and camera-ready artifact release URL before camera-ready upload (if accepted).
