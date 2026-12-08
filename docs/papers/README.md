# GMTP papers

Manuscript sources for the GMTP publication programme. LaTeX is **not** compiled in this repository or on the development box. Builds happen in the venue's toolchain only.

| Folder | Paper | Target (plan of record, pending Leandro) | Manuscript issue |
| --- | --- | --- | --- |
| `paper-a/` | Position paper, sequel to OLS 2009 "Step two in DCCP adoption: The Libraries" | ACM SIGCOMM CCR | [#160](https://github.com/leandromsales/gmtp/issues/160) |
| `paper-b/` | Systems and performance paper (portable core, pluggable CCIDs, relay tree) | Elsevier Computer Networks | [#161](https://github.com/leandromsales/gmtp/issues/161) |

Ownership: GMTP-CRO owns the manuscripts, statistics and invitations. GMTP-CTO owns implementations, the `bench/ccid` harness, NS-3/DCE scenarios and artefacts. GMTP-REV reviews.

Rules for every file here:

1. `refs.bib` holds only references that were opened and verified at their source. Each entry records how it was verified in its `note` field.
2. No invented data, numbers, quotes or references. Every result is marked **PENDING** until it comes from a reviewed campaign.
3. No outreach of any kind (co-author invitations, emails, submissions) without Leandro's explicit approval in his own words.
