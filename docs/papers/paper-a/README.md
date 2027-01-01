# Paper A: position paper (sequel to OLS 2009)

**Status:** first draft, 15 Dec 2026 (America/Maceio), not reviewed. All seven sections are written; 11 `\todo{}` markers remain in `main.tex` (listed below). Nothing here is final. Do **not** compile LaTeX on the box; the venue toolchain builds it.

**Working title (draft):** *After DCCP: Why Congestion-Controlled Datagram Transport Was Not Adopted, and What a Portable Implementation Must Do Differently*

**Sequel to:** L. M. de Sales, H. Oliveira, A. Perkusich, A. C. de Melo, "Step two in DCCP adoption: The Libraries," *Proceedings of the Linux Symposium*, 2009, pp. 239–250 ([PDF](https://www.kernel.org/doc/ols/2009/ols2009-pages-239-250.pdf)).

## Target venue (plan of record, pending Leandro)

1. **ACM SIGCOMM Computer Communication Review (CCR)**.
2. Choose between a *short technical paper* (strictly ≤ 6 two-column pages excluding references, peer reviewed) and an *editorial note* (not peer reviewed).
3. Implicit deadlines are 1 Dec, 1 Mar, 1 Jun and 1 Sep. A submission between 2 Dec 2026 and **1 Mar 2027** goes to the July 2027 issue. Source: [CCR instructions](https://ccronline.sigcomm.org/instructions-for-submission/).
4. Template: the ACM Master Article template (`acmart`), as in the [CCR sample](https://github.com/schmiste/ccr-template) (`\documentclass[sigconf]{acmart}`).

## Ownership

Since 5 Dec 2026 GMTP-CEO is the only GMTP bot and owns the manuscript, technical inputs and review preparation. Leandro owns the author list, the submission and any outreach (explicit approval required). Issues: [#160](https://github.com/leandromsales/gmtp/issues/160) (manuscript) and [#156](https://github.com/leandromsales/gmtp/issues/156) (technical inputs).

## What the first draft establishes (all from primary sources, opened 15 Dec 2026)

1. DCCP's initial Linux commit is `7c657876b63c` ("[DCCP]: Initial implementation", Arnaldo Carvalho de Melo, author date 10 Aug 2005, committed by David S. Miller on 29 Aug 2005). GitHub's compare API shows it is contained in tag `v2.6.14` (tagged 28 Oct 2005 UTC) and not in `v2.6.13`. This closes the "2.6.14 primary source" item of #156.
2. The retirement commit `2a63dd0edf38` is in `v6.16` and not in `v6.15`. Its rationale is quoted verbatim in Section 3.
3. The cold-open numbers were re-opened at their sources: Notícias da TV (more than 21 M devices, Brazil x Japan, 29 Jun 2026), Canaltech (CazéTV on YouTube 15–20 s behind Globo free-to-air; Globoplay 6–8 s), Veja (15 to 40 s), Sports Video Group/Phenix (Super Bowl LIX best platform 26 s). The SET "Guerra do delay" page returned HTTP 403 to the fetcher and is **not** cited.
4. The multi-OS table (Table 2) follows the README "Platform support" table at commit `55070114615f`: only the Linux kernel implementation (QEMU/KVM and ns-3 DCE) has really run; Windows, macOS and FreeBSD are CI loopback only; Android and Cortex-M4 are compile-only.

## Remaining TODOs in `main.tex`

1. Affiliation and e-mail (Q5).
2. Whether Linux ever merged RFC 6773 (DCCP-UDP); primary source needed.
3. Primary sources for distribution defaults, beyond the deprecation commit's own words.
4. Source for SCTP's "most visible deployment" being WebRTC data channels, and for user-space SCTP in browsers.
5. Sources for QUIC deployment share and user-space implementations, Linux MPTCP upstream version/commit, and UDP-Lite adoption (or drop UDP-Lite).
6. Operators' own documentation for in-network caches, HTTP adaptive streaming of live sport, and an LL-HLS primary source.
7. Citations for the 2014 thesis and GMTP papers with verified metadata.
8. Confirm the description of the first GMTP implementation (kernel module, NS-2) against the thesis.
9. Name the companion paper (Paper B, #161) once its venue is fixed.
10. Venues for the public debate (Q8).
11. Acknowledgements and funding (Q7).
12. In `refs.bib`, whether a GitHub repository can be cited in CCR or should become an artefact DOI (Q9).

## Questions for Leandro (co-author decisions; nothing is decided)

1. Q1: keep the working title, or change it?
2. Q2: co-authors. Invite Arnaldo Carvalho de Melo (co-author of OLS 2008/2009 and author of the initial DCCP commit)? Include Hyggo Oliveira and Angelo Perkusich (OLS co-authors, thesis advisors)?
3. Q3: Ian McDonald and Gerrit Renker (historical DCCP contributors): invite or not? The retirement commit cites the maintainer's inactivity, so any approach must be respectful.
4. Q4: the "creator of TCP who later proposed another Internet architecture" mentioned earlier was never named. Who is it (Van Jacobson? Vint Cerf? someone else), or drop the idea?
5. Q5: affiliation and e-mail exactly as they should appear.
6. Q6: keep the verbatim 2009 quote with its grammar errors, or paraphrase it?
7. Q7: acknowledgements and funding to declare.
8. Q8: submission type (short technical paper, peer reviewed, ≤ 6 pages, or editorial note) and the venues named in Section 6 for public debate (LPC, Netdev, IETF?).
9. Q9: first-person framing about the World Cup/CazéTV case, or neutral voice; and whether citing the GitHub repository is acceptable or an artefact DOI (e.g., Zenodo) should be created first.

No invitation, e-mail or submission has been sent, and none may be sent before Leandro's explicit approval.
