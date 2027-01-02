# Survey on large-scale live-video distribution (issue #50)

**Status:** working files, started 15 Dec 2026 (America/Maceio). Nothing here is final, and nothing has been sent to any venue, editor or co-author.

**Target:** IEEE Communications Surveys & Tutorials (COMST), alternative ACM Computing Surveys (CSUR). Tracking issue: [#50](https://github.com/leandromsales/gmtp/issues/50). Related: [#165](https://github.com/leandromsales/gmtp/issues/165) (technology study), [#169](https://github.com/leandromsales/gmtp/issues/169) (GMTP and IP), [#37](https://github.com/leandromsales/gmtp/issues/37), [#38](https://github.com/leandromsales/gmtp/issues/38), [#39](https://github.com/leandromsales/gmtp/issues/39), [#40](https://github.com/leandromsales/gmtp/issues/40).

**Neutrality rule (Leandro, #50):** GMTP is one point in the landscape, judged by the same criteria as every other solution. GMTP's own experimental comparison stays in Papers A and B. Authorship of GMTP is disclosed in the manuscript.

## Files in this folder

| File | What it is |
| --- | --- |
| `positioning-vs-bentaleb-tang.md` | Positioning table against Bentaleb et al. (COMST 2025/2026) and Tang et al. (COMST 2026), plus Peroni (CSUR 2025) and Dao (CSUR 2022). Answers the first condition of the feasibility study. |
| `delivery-technologies-study.md` | Study for #165: CDNs, ISP-embedded caches, QUIC/HTTP3, BGP anycast, MoQ, IP multicast and AMT. Comparison matrix, simulation baselines, findings. |
| `gmtp-does-not-replace-ip.md` | Note for #169: why GMTP is deployable on top of IP, what it costs, and what is still open. |
| `review-protocol-and-human-tasks.md` | Protocol for the survey's own literature search, double screening and kappa, and the list of steps that need Leandro or a second reviewer. |
| `verification-log.md` | One row per external source used in these files: grade, how it was checked, date. |

The manuscript sources are in `docs/papers/survey/` (separate pull request). The feasibility study (verdict GO WITH CONDITIONS, 21 Nov 2026), Leandro's introduction seed and the 26 related surveys (`related-surveys.bib`) were written earlier in the bot repository and are not duplicated here; they are cited by name where needed.

## Rules for every file here

1. Only sources that were opened and checked are cited. Each one has a row in `verification-log.md`. Nothing is quoted from memory.
2. Evidence grades: **A** = peer-reviewed paper, RFC, standard or IETF Internet-Draft (drafts are work in progress); **B** = vendor or operator engineering publication or official documentation (the source describes its own system); **C** = press, trade bodies, community wikis and social media.
3. Figures from grade B and C sources are labelled as reported, never as measurements.
4. Where a fact could not be verified, the text says so and the item is marked **PENDING**.
5. External URLs are written in code spans on purpose: the CI link checker (`lychee.toml`) rejects several publisher hosts that answer correctly from a normal browser.
