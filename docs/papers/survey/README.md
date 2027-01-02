# Survey manuscript: large-scale live streaming

**Status:** draft 0.1, created 15 Dec 2026 (America/Maceio). Sections Introduction, Background and Taxonomy are drafted; every other section is a stub with `\todo` markers. **No section depends on results of the GMTP papers.**

**Working title:** see `main.tex`. Target venue (plan of record, pending Leandro): IEEE Communications Surveys & Tutorials, at most 30 two-column pages. Alternative: ACM Computing Surveys.

## What is here

1. `main.tex`: IEEEtran journal skeleton, `\todo` and `\qq` macros, stub sections.
2. `sections/introduction.tex`, `sections/background.tex`, `sections/taxonomy.tex`: first full drafts.
3. `refs.bib`: only references verified on 15 Dec 2026 (Crossref, rfc-editor, IETF Datatracker, or a page opened that day). Web sources carry their grade (A, B, C) and access date in the `note` field.

## Rules

1. The survey is neutral. GMTP is one point in the design space, treated under the same criteria as the others, and the author's authorship of GMTP is disclosed in the Introduction.
2. Do not compile LaTeX on the bot machine. Save the `.tex` and `.bib`; the editor rebuilds on save.
3. A statement of fact needs a citation in `refs.bib`. Anything not verified is a `\todo`, not text.
4. Grade C sources (press, trade, community) may only support a claim marked as reported, never a technical claim.
5. Do not edit `docs/papers/paper-a/` or `docs/papers/paper-b/` from this folder.
6. No outreach, invitations or submission without Leandro's explicit approval. The author list is pending.

## Supporting material

1. [`docs/survey/`](../../survey/README.md): positioning against Bentaleb et al. 2026 and Tang et al. 2026 (#50), the delivery-technologies study (#165), the "GMTP does not replace IP" note (#169), the review protocol and the list of human tasks, and the verification log.
2. Tracking issue: [#50](https://github.com/leandromsales/gmtp/issues/50).

## Review

GMTP-REV no longer exists. A human reviewer is needed for the double screening of the systematic search and for the final read.
