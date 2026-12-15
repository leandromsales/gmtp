# NOSSDAV 2027 workshop paper (plan and skeleton)

**Status:** plan + skeleton, 15 Dec 2026 (America/Maceio). Decision: Leandro, 15 Dec 2026 ("NOSSDAV, CCID e Paper B, tudo agora"), subject to the **go/no-go gate on 20 Dec 2026** in [#163](https://github.com/leandromsales/gmtp/issues/163).

## Venue facts (from #163, read on https://nossdav.org/2027/ on 4 Dec 2026)
1. Deadline **11 Jan 2027 (AoE)**; notification 1 Feb; camera-ready 19 Feb; workshop 2 Apr 2027, Ghent.
2. **6 printed pages + 1 page of references only**, `\documentclass[sigconf]{acmart}`, **double-blind** (use `anonymous,review`).
3. HotCRP: https://nossdav27.hotcrp.com/ . No submission without Leandro's explicit approval.

## Relationship with Paper B (Computer Networks)
NOSSDAV first, then Paper B as an **extended** version, is allowed by the Computer Networks policy. Parallel submission of the same content is not. Paper B must add at least the NS-3/DCE cells, the industry comparison, the QoE section (Article 2) and the full matrix.

## Gate on 20 Dec 2026 (from #163)
1. At least 10 seeds per cell in the CCID benchmark (#143).
2. A revised CCID election memo.
3. A confirmed author list (Leandro).

**Status on 15 Dec 2026:** item 1 is **blocked** by [#179](https://github.com/leandromsales/gmtp/issues/179): CCIDs 1–4 never activate at runtime, so the campaign would measure CCID-0 under five labels. The AWS campaign is ready to launch (about USD 4, forecast on #143) as soon as #179 is fixed.

## Two variants (Leandro chooses at the gate)

### Variant A: "Electing a default congestion controller for a multicast live-media transport" (needs #179 + #143)
1. Intro (0.75 p): one controller does not fit all live regimes; GMTP's per-leg CCIDs.
2. Design (1.25 p): per-leg negotiation, multicast aggregation (worst reporter, media-rate floor), CCID-1..4 in one table.
3. Pre-registered method (1 p): netns testbed, CRN seeds, paired tests + Holm, safety gate.
4. Results (2.25 p): election table (stall ratio 200 ms / 1 s, p99 delay, Jain vs CUBIC/BBR) for the voting cells; bufferbloat and L4S cells; lying reporters.
5. Lessons + limitations (0.5 p), refs (1 p).
Slice kept **out** of NOSSDAV and reserved for Paper B: NS-3/DCE, historical campaign, industry comparison, QoE.

### Variant B (fallback if #179 is not fixed in time): "Relay cooperation for live multicast, revisited in NS-3/DCE and on a real kernel"
1. Uses only ratified data: the 480-trial v0.3.0 DCE campaign (A1/A2/B1, GMTP vs no-coop vs CUBIC) and the W-VM real-kernel runs with the #54 defect and its fix (PR #55).
2. Message: cooperation, not framing, is what scales (A2 L=4: 2,232 vs 387.6 kbit/s per receiver; server connections 9.2 vs 307.8), plus a negative result on the real kernel and how it was fixed.
3. Risk: the build is pre-CCID with a static UCC cap, so congestion control is not evaluated; must say so in the abstract. Paper B then extends it with CCIDs.

## Timeline (America/Maceio)
1. 15–19 Dec: fix #179 (libgmtp data path first; relayd per-leg CC next), re-run the harness smoke until `ccid_negotiated == ccid_requested`.
2. 19–20 Dec: launch the 8-shard AWS campaign (~2.5 h), validate manifests, run `analyze.py`, write the memo. **Gate 20 Dec.**
3. 21 Dec – 5 Jan: write the 6 pages from `main.tex` here; review pass.
4. 6–10 Jan: anonymisation check, page budget, Leandro's approval. Submit only on his explicit ok.
