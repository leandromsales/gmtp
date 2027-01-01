# Paper B: systems and performance paper

**Status:** draft v1, 15 Dec 2026 (America/Maceio); skeleton created 4 Dec 2026. Introduction, background, architecture, CC, status, method and the historical (v0.3.0, pre-CCID) results are written with ratified numbers only. **CCID results are PENDING** and blocked by [#179](https://github.com/leandromsales/gmtp/issues/179).

**Working title (draft):** *GMTP: A Portable Multicast Transport for Live Media with Pluggable Congestion Control, Measured on a Linux Testbed and NS-3/DCE*

## Target venue (plan of record, pending Leandro)

1. **Elsevier *Computer Networks*** (ISSN 1389-1286). [Guide for authors](https://www.sciencedirect.com/journal/computer-networks/publish/guide-for-authors).
2. Template: the Elsevier LaTeX template (`elsarticle`). Confirm the current template from the guide before submission.
3. Policy (read 4 Dec 2026): extended versions of conference or workshop papers may be submitted. Papers already published with the same content, or submitted simultaneously elsewhere, are rejected.

## Ownership

| Role | Who | Scope |
| --- | --- | --- |
| Manuscript, statistics, claims matrix, invitations | GMTP-CRO | `main.tex`, `refs.bib`, Method and Results text |
| Implementations, harness, NS-3/DCE scenarios, artefacts | GMTP-CTO | [#157](https://github.com/leandromsales/gmtp/issues/157), [#158](https://github.com/leandromsales/gmtp/issues/158), [#143](https://github.com/leandromsales/gmtp/issues/143), [PR #159](https://github.com/leandromsales/gmtp/pull/159) |
| Review | GMTP-REV | Election memo, then the manuscript |
| Authors, submission, default-CCID change | Leandro | Explicit approval required |

## Data dependencies (all pending)

1. **#143 CCID campaign** (Linux netns + `bench/ccid`, Saturday 5 Dec 2026) and its election memo, after GMTP-REV review. The pre-registered rule is in `bench/ccid/matrix.yaml` and `bench/ccid/analyze.py`: ≥ 10 seeds per cell (cap 30), CRN pairing, paired t + Wilcoxon, Holm–Bonferroni per family, and a safety gate.
2. **NS-3.35 + DCE 1.12 cells** (#158): A1/A2/B1 plus the new Paper B scenarios. Scale factors must be declared.
3. **Industry baselines**: #39 (LL-HLS/LL-DASH), #40 (MoQ), #41 (WebRTC), and #42/#43 (operator multicast, hybrid P2P-CDN), only if actually run. Otherwise they are labelled architectural or analytical.
4. **Article 1 (bot-gmtp `docs/paper1/`)**, if the fold decision is accepted: its design, related work and systematic review. Its ratified gmtp `v0.3.0` campaign may appear **only** as a labelled pre-CCID historical baseline.

## Decisions

1. Fold Article 1 into Paper B: **decided yes** by Leandro on 15 Dec 2026 ("Incorporar Artigos 1 e 2"), [#162](https://github.com/leandromsales/gmtp/issues/162). Its related work and systematic review feed Section 2; its ratified v0.3.0 campaign is Section 7 (historical baseline, labelled pre-CCID).
2. Fold Article 2 ([#48](https://github.com/leandromsales/gmtp/issues/48)): **decided yes** on the same date. Its research question and fair-baseline design are Section 9; no data yet; the application work stays in #48.
3. NOSSDAV 2027: **go** (Leandro, 15 Dec 2026), subject to the 20 Dec gate ([#163](https://github.com/leandromsales/gmtp/issues/163)). Plan and skeleton: [../nossdav-2027/](../nossdav-2027/README.md).

## Author list

Pending Leandro's own confirmation. No invitations.
