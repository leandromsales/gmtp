# Paper A: position paper (sequel to OLS 2009)

**Status:** skeleton, created 4 Dec 2026 (America/Maceio). No section is drafted. Nothing here is final.

**Working title (draft):** *After DCCP: Why Congestion-Controlled Datagram Transport Was Not Adopted, and What a Portable Implementation Must Do Differently*

**Sequel to:** L. M. de Sales, H. Oliveira, A. Perkusich, A. C. de Melo, "Step two in DCCP adoption: The Libraries," *Proceedings of the Linux Symposium*, 2009, pp. 239–250 ([PDF](https://www.kernel.org/doc/ols/2009/ols2009-pages-239-250.pdf)).

## Target venue (plan of record, pending Leandro)

1. **ACM SIGCOMM Computer Communication Review (CCR)**.
2. Choose between a *short technical paper* (strictly ≤ 6 two-column pages excluding references, peer reviewed) and an *editorial note* (not peer reviewed).
3. Implicit deadlines are 1 Dec, 1 Mar, 1 Jun and 1 Sep. A submission between 2 Dec 2026 and **1 Mar 2027** goes to the July 2027 issue. Source: [CCR instructions](https://ccronline.sigcomm.org/instructions-for-submission/).
4. Template: the ACM Master Article template (`acmart`), as in the [CCR sample](https://github.com/schmiste/ccr-template) (`\documentclass[sigconf]{acmart}`).

## Ownership

| Role | Who | Scope |
| --- | --- | --- |
| Manuscript, claims, related work, invitations | GMTP-CRO | `main.tex`, `refs.bib`, author list (after Leandro names it) |
| Technical inputs | GMTP-CTO | [#156](https://github.com/leandromsales/gmtp/issues/156): DCCP/SCTP kernel timeline with primary sources, GMTP multi-OS status |
| Review | GMTP-REV | After a full draft exists |
| Authors, submission, any outreach | Leandro | Explicit approval required |

## Data and input dependencies

1. #156 item 1: DCCP-in-Linux timeline. Four primary sources are already verified in `refs.bib`: the 2021 MAINTAINERS change, the 2023 deprecation notice, the 2025 "net: Retire DCCP socket." commit and the 6.16 net-next merge. The merge into 2.6.14 still needs a primary source.
2. #156 item 2: SCTP, UDP-Lite, MPTCP and QUIC adoption facts, with sources.
3. #156 item 3: an honest GMTP multi-OS status table, each row tied to a merged PR/SHA.
4. Cold-open numbers on live sport at mega-event scale come from bot-gmtp `docs/survey/introduction-seed.md` and must be **re-verified** before use.
5. No CCID results in this paper. There is one pointer paragraph to Paper B.

## Author list

Leandro only, until Leandro confirms co-authors in his own words. The candidate list is in bot-gmtp `cto/paper-a-position-outline.md` §3. **No invitation has been sent, and none may be sent before that confirmation.**
