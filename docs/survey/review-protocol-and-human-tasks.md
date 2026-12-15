# Review protocol for the survey, and what needs a human

**Status:** protocol v0 (draft), 15 Dec 2026 (America/Maceio). It extends the provisional systematic review of Article 1 (protocol v2 to v5, in the bot repository at `docs/paper1/systematic-review/`, issue #38) to the broader scope of the survey (#50). Nothing in this file was executed against a login-protected database. The search syntax for those databases is **untested**; it must be tried in each interface.

## 1. Where the underlying review stands (read on 15 Dec 2026)

1. **26 findings of GMTP-REV review v1.** Every one was mapped to a change or a reason in `response-to-review-v1.md` (21 Nov 2026). Later reviews (v2 to v5) added findings up to number 59, answered in `response-to-review-v2.md` to `response-to-review-v5.md`. Counts after v2: 14,674 database hits, 5,892 records after de-duplication, all hand-screened with a recorded reason; 1,517 sent to full text, 112 secondary studies, 4,263 excluded.
2. **Agreement.** Blind second screening by GMTP-REV of a frozen sample: κ = 0.79 (v1: 0.51); Q12 sample (188 records) κ = 0.786 (95% CI 0.659–0.901); external-set screening κ = 0.778 (95% CI 0.640–0.892). The independent recall of the v2 strings against references of related surveys is 117/195 = 60.0% (53.0–66.6%); with Q12 (post hoc, never reported as recall) 74.9%.
3. **Still open (from the protocol, section 9, and the v5 response).** The native IEEE Xplore, Scopus, Web of Science and ACM DL searches; full-text eligibility of 1,506 + 199 records; a blind full-text round of at least 20% with QA; items v1-14, v1-17 and v1-20 carried forward; a larger hold-out set. DBLP stays blocked by a bot challenge. Until closed, the work must be called a **provisional** systematic review.
4. **What this means for the survey.** The corpus is a good seed, but its research questions were built to choose baselines for GMTP. The survey has different questions (section 2), so the screening criteria need an extension and a new round on the added records. The v1 findings that were about GMTP-specific bias (for example the Q12 block) must be re-read with that in mind.

## 2. Research questions of the survey

1. **S-RQ1.** What makes live delivery latency grow with audience size (concurrency, flash crowds, origin load, buffers, multi-tier caching)?
2. **S-RQ2.** Which delivery architectures (HAS and LL-HAS with CDN and multi-CDN, ISP-embedded caches, multicast and M-ABR, MoQ and QUIC relays, WebRTC at scale, P2P and hybrid, ICN, network-layer relaying) bound latency at 10^5 to 10^8 viewers, and with what evidence?
3. **S-RQ3.** How large is the latency spread between viewers of the same event (same platform and across platforms), how is it measured, and which mitigations exist?
4. **S-RQ4.** What was measured at real mega-events (audience, delay against broadcast), by whom, and with what evidence grade?
5. **S-RQ5.** Which proposals were evaluated at realistic concurrency, and which ones publish code and traces?

## 3. Sources and search plan

| Source | Status | Action |
| --- | --- | --- |
| OpenAlex, Semantic Scholar, arXiv | Run for Article 1 (21 Nov 2026) with strings Q1–Q12 | Re-run with the added blocks in section 4 |
| IEEE Xplore, ACM DL, Scopus, Web of Science | **Not run.** They need the CAPES Periódicos login through UFAL | **Human step 1** |
| DBLP | Blocked by a bot challenge; not bypassed | Optional: manual queries by a person, or skip and say so |
| IETF Datatracker | Run in v1 (589 titles) | Re-run for MoQ, QUIC multicast, HLS drafts (state as of the search date) |
| Grey literature (industry blogs, standards bodies, press measurements) | Partly collected (feasibility study, #165) | Follow the grey-literature policy in section 6 |
| Backward and forward snowballing from COMST/CSUR surveys | One level done | Add Bentaleb 2025/2026 and Tang 2026 reference lists (both are open to read) |

## 4. Added search blocks (to be tried in each database)

Base blocks, to be translated by the same script that produced the Article 1 strings (`audit/v2/blocks.py` in the bot repository). Syntax below is the **intended logic**; adapt to each interface.

1. **Scale block (new):** "mega-event" OR "large-scale" OR "millions of viewers" OR "concurrent viewers" OR "flash crowd" OR "audience" OR "sports event" OR "World Cup" OR "Super Bowl".
2. **Spread block (new):** "synchronization" OR "synchronisation" OR "inter-destination" OR IDMS OR "latency spread" OR "playback drift" OR "audience drift" OR "co-watching" OR "second screen".
3. **Reuse:** the LIVE block and Q1–Q12 delivery blocks of Article 1.
4. **Queries:** (LIVE) AND (Scale); (LIVE) AND (Spread); (LIVE) AND (Q1 OR Q3 OR Q7 OR Q11) restricted to 2015–2026 for the architecture branches; one query for surveys: (LIVE) AND (survey OR review OR tutorial OR "state of the art").
5. **Record for every run:** database, exact string, filters, date and hour, number of hits, export file name and SHA-256, as in `audit/v2/search-log-v2.csv`.

## 5. Selection criteria (proposal)

1. **Include:** peer-reviewed studies, standards and Internet-Drafts (graded), and measurement studies about one-to-many live video distribution at audience scale, latency, or viewer synchronisation, 2015–2026; earlier foundational work only through snowballing.
2. **Exclude:** videoconferencing, cloud gaming and XR interactivity (Tang et al. cover them); pure codec work; ABR algorithm catalogues (Bentaleb et al. 2019); QoE modelling (Barakabitze et al. 2020); 360° and volumetric video; duplicates; non-English without a retrievable abstract in English (record as E-language).
3. **Evidence grade** at extraction: A (peer-reviewed, RFC, standard, draft), B (vendor or operator engineering source), C (press, community, social). Grade C is used for motivation and never for comparison tables.

## 6. Grey-literature policy

1. Search the web and fetch every page; record URL, publisher, date and the sentence supporting each use.
2. A figure from a vendor is reported as "reported by the vendor", with the measurement point if given.
3. Press measurements are single-device observations unless the source says otherwise; use them as illustration.
4. No unpublished figure, personal communication or social post is cited as a measurement.

## 7. Double screening and kappa

1. **Unit:** title and abstract first, then full text.
2. **Sample:** a frozen random 20% of the **new** records (those added by the blocks in section 4), seed recorded, plus a 20% blind full-text round (as the Article 1 protocol requires).
3. **Blindness:** the second screener sees neither the first screener's codes nor which database retrieved the record. Codes are the criterion identifiers (INC, E1..E9, SEC), not free text.
4. **Statistic:** Cohen's κ on the include/exclude decision, with a 95% confidence interval; disagreements are adjudicated by a third person or, failing that, discussed and recorded; report κ before adjudication.
5. **Target:** κ at or above the level already obtained in Article 1 (0.78–0.79) is the reference. The final threshold is a decision of the authors; this note proposes to report whatever is obtained with its interval, and to stop and train if κ < 0.60.
6. **Files:** CSV per round with a checksum, committed with the codes.

## 8. What Leandro (or a second reviewer) must do or decide

1. **Run the native database searches** in IEEE Xplore, ACM DL, Scopus and Web of Science through the CAPES Periódicos login of UFAL. The box cannot log in and will not try. Save each export (RIS or BibTeX or CSV) with the exact query text and date; send the files to the bucket and tell GMTP-CEO the path. Estimated effort: about half a day for four databases once the strings are adapted.
2. **Name the second reviewer.** GMTP-REV no longer exists under the single-bot model. A human reviewer is the clean option (a student or colleague). If you prefer an AI second screener, record that choice, because the kappa then measures AI–AI agreement and the paper must say so. Decision needed.
3. **Confirm the survey scope** against the Article 1 corpus: reuse of the 5,892 records, and new blocks (section 4).
4. **Provide full texts** that are behind a paywall and not open access (the box can only read open copies).
5. **Authors and affiliations.** Who is on the author list, in what order? No invitation or email is sent without your explicit approval.
6. **Pre-submission enquiry** to the COMST Editor-in-Chief with the one-page positioning table: approve or decline. It is an external message.
7. **Re-check the calls** of COMST and CSUR before submission (feasibility study, #50 venue check).
8. **Supply or point to the thesis excerpt** for #169 (incremental relay deployment, 2014) and **retrieve the Anatel report table** for the Brazilian ISP share (#169 section 7).
9. **Decide the manuscript title** among the two options of the feasibility study, or propose another.

## 9. What GMTP-CEO will do next without waiting

1. Extend the manuscript sections (mega-event evidence, why latency grows, latency spread) from verified sources.
2. Download and re-read both COMST surveys in full (Tang is open access), update the positioning table and keyword counts.
3. Run the Datatracker and OpenAlex part of the new blocks, recording hits and hashes.
4. Prepare the adapted strings per database so that step 1 of section 8 takes minutes.
