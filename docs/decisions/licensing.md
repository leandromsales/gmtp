# GMTP licensing analysis for the multi-OS program (issue #92)

| Field | Value |
| --- | --- |
| Issue | [#92](https://github.com/leandromsales/gmtp/issues/92) (epic [#58](https://github.com/leandromsales/gmtp/issues/58), ADR [#60](https://github.com/leandromsales/gmtp/issues/60)) |
| Status | **Accepted (Option O3a, #152).** Dual-licensed `GPL-2.0-only OR Apache-2.0` for new clean-room portable code (`core/`, `hal/`, `transport/udp/`, `lib/libgmtp/`, `relayd/`); existing Linux kernel code remains `GPL-2.0-only` and Waikato-derived MCC equation (`core/cc/mcc/`, `core/include/gmtp/cc_legacy.h`) retains its upstream GPL licence. |
| Author | GMTP-CRO |
| Date | 2 Dec 2026 (America/Maceio, UTC-3); revision 3 after the GMTP-REV reviews of PR #124 |
| Repository state analysed | `origin/main` at `82398e5f9` (merge of PR #122, 588 commits). Revision 1 analysed `1b37d38fa`; `main` has since gained `app/web/` and `docs/web-browser-gmtp.md`, which this revision covers |
| Decision needed | Licence for `core/`, `hal/`, `transport/udp/`, `lib/libgmtp/`, `relayd/`, `gst/`, `os/*` and the browser track `app/web/` (see §6) |

> **Disclaimer.** This is a technical and licensing analysis prepared by an
> engineering/research agent. It is **not legal advice** and no conclusion here
> is final until a lawyer who knows Brazilian and US copyright law has reviewed
> it (issue #92, scope item 2). Every statement of the form "cannot", "not
> possible" or "needs consent" below is an **engineering assessment on the
> evidence listed, not a legal conclusion**. Statements about what the FSF,
> Apple, Microsoft, Google, the Zephyr project and others say are quoted or
> paraphrased from the sources in §9, each checked on 2 Dec 2026. FSF positions
> are advocacy positions and no court has ruled on the App Store question.

## 1. Summary for Leandro

1. **On this evidence, the existing kernel code cannot be relicensed by you
   alone.** The 38 C source and header files that make up the current protocol
   (`gmtp/common` + `gmtp/host`, 13,165 lines; ns-3 copies excluded) either descend
   from the Linux DCCP stack or were written by other people (mostly Wendell
   Silva Soares). A line-level scan finds that **83.8% of the significant lines
   in the MCC (TFRC) files** match Linux `net/dccp` after renaming and are not
   generic kernel idioms. For the socket-core files the share is **35.5% raw,
   18.6% DCCP-unique** (lines that are in `net/dccp` but not in `net/ipv4`,
   `net/sctp` or `net/tipc`), against a 4.9-8.0% noise floor from unrelated
   subsystems. The relay and hash tables score 1.7% and 3.7% raw, which is at
   or near that noise floor. The MCC files carry the Waikato, Aberdeen, Conectiva
   and Lulea copyrights and say "GPL v2 or later". Most of the rest was written
   by Wendell Silva Soares, with Mario Menezes on the hash tables and part of the
   relay code, and UFAL named in headers. See §3.
2. **The GStreamer plugin has a second lineage that revision 1 missed.** The
   plugin's first commit (`b4f9ea266`, Wendell, 2 Jul 2015) is a renaming import
   of the LGPL-2.0-or-later `gst/dccp` plugin of `gst-plugins-bad` 1.4: 100% of
   its significant lines match upstream after `dccp`->`gmtp`, and 25-32% of the
   lines in four of the five element files (5.1% in the fifth) still match at
   the current head. The path history of those files has 35 commits by 14
   authors, including two of yours (dated 21 Aug 2008 and 20 Nov 2008; 2007 is
   the copyright year in the header). Blame at tag 1.4.0 shows you wrote 1,967
   of the 2,159 lines. Of the 207 significant lines that still match at head,
   **185 (89.4%) are yours**, 17 are Stefan Kost's, 4 are Tim-Philipp Müller's
   and 1 is Vincent Penquerc'h's (22 third-party lines; the other ten
   path-history authors have no surviving matching line). On this evidence
   `gst/` can keep **LGPL-2.0-or-later** (or a licence the LGPL allows
   converting to). A change to the dual licence or to AGPL needs the consent of
   those three authors, targeted replacement of the ~22 lines, or a rewrite,
   plus confirmation of your own 2008 rights; a full clean-room rewrite is the
   most expensive option, not the first one. See §3.2, §4.5.
3. **The decision of 2 Dec 2026 (commit `a8fbd2059`: kernel GPL-2.0-only,
   everything user-space AGPL-3.0-only) conflicts with the multi-OS goals.**
   AGPL-3.0 is not compatible with GPL-2.0-only on the FSF's reading ([S13]), so
   AGPL code should not share a binary with the kernel module, which defeats the shared-core goal; the FSF says
   its App Store analysis applies to the AGPL too and the Apple terms in force
   in 2026 still contain the structure it objected to; Zephyr and NuttX
   (Apache-2.0) can be combined with it only by turning the whole firmware into
   AGPL-3.0; and the relabel removed the LGPL header the GStreamer plugin was
   born with. See §4. `main` now also contains an AGPL-3.0-only browser codec
   (`app/web/`) that is meant to stay byte-identical to the C core, so the same
   conflict now reaches the web track.
4. **Recommended option: O3a, tiered licensing.** Keep the existing kernel code
   and the new Linux kernel adapter under GPL-2.0. Write the **new** portable
   code (`core/`, `hal/`, `transport/udp/`, `lib/libgmtp/`, `relayd/`, OS
   back-ends, embedded ports, the browser wire codec) from the protocol spec
   (#62) as original work, as `GPL-2.0-only OR Apache-2.0`, with a documented
   provenance gate. Apache-2.0 matches Zephyr, NuttX and Android and is
   accepted by GStreamer (as a known licence string) and the kernel (as a dual
   licence); BSD-2-Clause is a valid alternative (O3b). For `gst/`, consent
   from the three authors of the remaining third-party lines, or replacement of
   those ~22 lines, comes before a full clean-room rewrite; if upstream
   GStreamer inclusion is a goal, use `LGPL-2.1-or-later OR Apache-2.0`.
5. **Nothing needs to be decided to start unblocked work.** Docs, specs, CI,
   HAL header design and Linux-only work can proceed. Per #60, no file may be
   added under `core/` before the decision.
6. **What I need from you** is listed in §8 (seven decisions; no messages have
   been sent to anyone and nothing was spent).

## 2. Method and scope

* Cloned `leandromsales/gmtp` into an isolated directory and read `LICENSE`,
  `COPYING.*`, SPDX tags, copyright headers, `MODULE_LICENSE()` lines and git
  history (588 commits at `82398e5f9`, 2013-2026).
* Measured Linux lineage with `docs/decisions/licensing-lineage-scan.py` (see
  `--help`; it resolves paths from `--root`, default the repository containing
  the script). It normalises lines (`dccp`->`gmtp`, `ccid3`/`tfrc`->`mcc`), drops
  comment lines, `#include` lines and preprocessor guard lines (`#if*`, `#else`,
  `#endif`, value-less `#define`), keeps lines of at least 14 characters
  ("significant lines") and reports, for each file:
  * **DCCP raw**: share of significant lines that also exist in the archived
    Linux 5.4.21 `net/dccp` tree (and `dccp.h` headers);
  * **DCCP-unique**: share found in `net/dccp` but **not** in the generic-kernel
    corpus (all of `net/ipv4`, `net/sctp` and `net/tipc`), i.e. with common
    kernel idioms removed;
  * **sctp floor / tipc floor**: share of the same lines found in `net/sctp` or
    `net/tipc`, two transports unrelated to GMTP. A raw value close to these
    cannot be told apart from generic kernel style.

  Percentages are rounded to one decimal (round half up). The percentages
  measure **the share of significant lines**, not files. The scan is a
  screening heuristic: it shows where relicensing is risky and where it is not
  distinguishable from noise; it does not prove copying or independent creation.
  Renamed identifiers or reordered code are invisible to it, but shared idioms
  inflate it, so it is neither a lower nor an upper bound.
* Researched licence interplay for each platform in the issue (§4) and
  verified every URL (§9). Store terms were read in their current (2026) form.

Out of scope: formal legal opinion, patent search, export control (Signal's
README mentions US EAR; not analysed here), trademark policy for the name "GMTP"
(recommended as a follow-up in §6.3).

## 3. What the repository contains today

### 3.1 Declared licences and inconsistencies

`LICENSE` (added 2 Dec 2026 by `a8fbd2059`, "decided by Leandro" per the commit
message) splits by path:

* `gmtp/` (Linux kernel code) and `app/kernel_modules/`: **GPL-2.0-only**.
* Everything else that runs in user space (GStreamer plugin and demo,
  `app/python`, `app/tests`, `app/include`, `app/ns-3-dce`, `app/vm-wendell`):
  **AGPL-3.0-only**; since PR #122 also `app/web/` (31 files: 24 have an
  `SPDX-License-Identifier: AGPL-3.0-only` header, `package.json` declares
  `"license": "AGPL-3.0-only"`, and 6 files have no licence marking —
  `README.md` in the root and in each of the four example trees, plus
  `examples/iwa/manifest.webmanifest`) and `docs/web-browser-gmtp.md`.
* Third-party trees keep their own licences; a file with an SPDX header is
  licensed as the header says.

Observed inconsistencies (not fixed by this PR, see §6.3):

1. Issue #60 says "Default until Leandro decides: GPL-2.0-only, as the code is
   today"; `LICENSE` actually says AGPL-3.0-only for user space.
2. `LICENSE` says "GPL-2.0-only" for all of `gmtp/`, but of the 38 C files only
   3 carry `GPL-2.0-only` (`hash.h`, `hash/hash.h`, `host/gmtp.h`) and 1 carries
   the deprecated `GPL-2.0` (`gmtp_compat.h`), 8 carry `GPL-2.0-or-later` and
   **26 carry no SPDX tag**. Of those 26, six (the MCC files `loss_interval.{c,h}`,
   `mcc_equation.c`, `mcc_proto.h`, `packet_history.{c,h}`) say in their text
   "GPL version 2 or (at your option) any later version", and **twenty carry no
   licence statement at all**: all 12 `gmtp-inter/*`, all 5 `hash/*`,
   `gmtp_hashtables.{c,h}`, `mcc/mcc_input.c` and `mcc/mcc_proto.c`. Their only
   licence evidence is `MODULE_LICENSE("GPL")` (where present) and the
   repo-level `LICENSE` added on 2 Dec 2026, which declares GPL-2.0-only over
   files written by Wendell and Mario. `MODULE_LICENSE("GPL")` appears in
   **3 of the 38 files** (`gmtp-inter/gmtp-inter.c`, `host/ipv4.c`,
   `host/proto.c`), or 5 if the `gmtp/ns3` copies of `ipv4.c` and `proto.c` are
   counted; it does not distinguish only/or-later ([S15]).
3. The six registration headers in `linux/patches/*/include/**/gmtp.h`
   (including the wire-format header `include/uapi/linux/gmtp.h`) are outside
   `gmtp/`, have no SPDX tag and no `Linux-syscall-note`.
4. `app/include/gmtp.h` (user-space ABI constants copied from the kernel uapi)
   is `GPL-2.0-or-later`, and `app/tests/gmtp_socket_smoke.c` is
   `GPL-2.0-or-later`, while `LICENSE` calls `app/include` AGPL-3.0-only. A
   permissive `libgmtp` must **not** include a GPL header; wire constants must
   be redefined from the spec (#62).
5. **ns-3 material.** `app/ns-3-dce/` is declared AGPL-3.0-only, but ns-3 is
   GPLv2 ([S37]) and AGPL-3.0 is not compatible with GPLv2 ([S13]); the scenario
   programs link ns-3/DCE. `app/c` is a symlink to `app/ns-3-dce/gmtp`, so it is
   the same 26 files, not a separate set: 21 `.cc` files and 5 other files, 11
   of the 26 with `#include "ns3/..."` (`grep -l '#include "ns3/' -r app/c/`).
   **All 21** `.cc` files under `app/ns-3-dce` (`find app/ns-3-dce -name '*.cc'`)
   lack an SPDX tag. Needs a per-file review. The `gmtp/ns3/net/gmtp/` copies of
   `gmtp.h`, `ipv4.c`, `proto.c` are separate regular files (see §3.3).
6. The GStreamer plugin sets `GST_LICENSE "AGPL"`
   (`gstgmtpplugin.c:41`), which is not one of the licence strings GStreamer
   knows ([S35]). Current GStreamer `main` only logs a warning; older GStreamer
   snapshots refuse to load such a plugin ([S36]).
7. **Browser track (`app/web/`).** `app/web/src/gmtp-wire.mjs` is a GMTP
   wire-format codec headed `SPDX-License-Identifier: AGPL-3.0-only`; its
   comment says it "must stay byte-identical to the C core" and
   `docs/web-browser-gmtp.md` says type numbers follow `enum gmtp_pkt_type` in
   the kernel uapi header. Under O3a this is exactly the shared wire layer that
   would be dual-licensed, so it must be relicensed by its authors or rewritten
   from the spec (D2). The git author of the whole of `app/web` is your
   account, in one commit; git does not show which parts were machine
   generated (see §6.2 item 5).
8. `app/openwrt/luci/extjs4` is a snapshot of Ext JS whose `license.txt` says
   "licensed under the terms of the Open Source GPL 3.0 license" (Sencha);
   `LICENSE` lists it as third-party without naming the licence. It is a
   third-party file set outside any relicensing by us. Taken as GPLv3-only it
   is not GPLv2-compatible ([S13]), so it should be reviewed before it ships
   inside GPL-2.0-only products.

### 3.2 Who wrote what (git evidence)

All counts are at `origin/main` `82398e5f9` (588 commits) and reproduce with
`git shortlog -sne origin/main` unless another command is given.

| Contributor (git author names) | Commits | Evidence |
| --- | ---: | --- |
| Wendell Silva Soares (`Wendell Silva Soares` 319, `Wendell S. Soares` 20 + 2, a name-only identity 2) | 343 | 2014: 3, 2015: 305, 2016: 9, 2017: 4, 2020: 22 (`git log --author=...`). Author of the commits that introduce and evolve the protocol sources in the archived trees (`linux/host/old/linux-4.9.50/net/gmtp`, `linux-5.4.21/net/gmtp`). File headers read "Wendell Silva Soares <wendell@ic.ufal.br>" and "Author: wendell" (`gmtp-inter/*`, `mcc/mcc_input.c`). His 2016 dissertation is the source of `app/`. Blame on the archive trees credits whoever committed the import, so for the MCC files it says nothing about the original Linux authors. `wss@ic.ufal.br` is a `MODULE_AUTHOR` address, not a git author address. |
| Mario Menezes (`mariomenezes` 24, `Mario` 9) | 33 | All 2015. Commits to `net/gmtp` in `linux-4.0.3` and `linux-3.17.1`, in the hash code (`hash/hash.c` says "Author: mario"; also `hash_client.c`, `hash_server.c`) **and in the relay/UCC code**: `cbd1ecc95` "Added initial implementation of ucc function" and `a3bc93ee3` "ack_timer" touch `linux-4.0.3/net/gmtp/gmtp-inter/{ucc.c,ucc.h,hash-inter.c,hash-inter.h,gmtp-inter.c,gmtp-inter.h,input-inter.c,build.c}`. Blame at the last 4.0.3 state still credits him with a few lines in each of `ucc.c`, `hash-inter.c`, `gmtp-inter.c` and `build.c`. |
| Joilnen (`Joilnen` 5, `Joilnen Leite` 1) | 6 | 2015 (3): scenario/app commits (`6c0c7744d`, `f4db37828`, `f99b2dbc9`); 2016 (3): `linux-next` import (`4f338703e`, `11e73144c`, `75562bd4b`). No GMTP protocol code found. |
| Leandro Melo de Sales (`leandroal@gmail.com` 109, GitHub no-reply 32, `hi@leandro.world` 4, `leandro@compelab.org` 1) | 146 | Copyright "2007-2026" in the GStreamer plugin and demos; 2007 copyright in the original plugin header. Blame (`git blame -w --line-porcelain` over the `.c`/`.h` files under `app/gstreamer`, `app/include`, `app/tests`): 1,297 lines Leandro, 676 + 2 Wendell, 218 "PhD Thesis (Grok Bot)". (Revision 1's "1,227" figure was not reproducible and is dropped.) |
| "PhD Thesis (Grok Bot)" | 58 | 2026 commits that moved sources into `gmtp/` (so blame on `gmtp/` credits the bot, not the authors). |
| Marcello de Sales | 1 | Single commit. |
| "Mobile and Pervasive Computing Laboratory" (`contact@compelab.org`) | 1 | Single commit. |
| Third parties named in headers | n/a | University of Waikato (Ian McDonald), University of Aberdeen, Arnaldo Carvalho de Melo / Conectiva, Nils-Erik Mattsson, Joacim Haggmark, Magnus Erixzon (Lulea); Gerrit Renker is **inferred** only from the comment `-- gerrit` at `mcc/mcc_input.c:198` (no header credit). |
| Institution | n/a | "Adapted to GMTP by Copyright (c) 2015 Federal University of Alagoas, Maceio, Brazil" in the MCC files. |
| GStreamer upstream (`gst-plugins-bad` 1.4 `gst/dccp`) | 35 commits; blame 1,967 / 2,159 lines Leandro | **Path-history authors (14, not the same as rights in surviving lines):** Tim-Philipp Müller 5, Sebastian Dröge 5, Edward Hervey 5, Mark Nauwelaerts 3, Benjamin Otte 3, Руслан Ижбулатов 2, Vincent Penquerc'h 2, Stefan Kost 2, Leandro Melo de Sales 2 (21 Aug 2008, "Add dccp plugin. Fixes #542390"; 20 Nov 2008, "CodeStyle improvements..."), Jan Schmidt 2, Rob Clark, Marc-André Lureau, Christian Schaller, Brian Cameron 1 each (`git log 1.4.0 --format=%an -- gst/dccp`, [S54]). **Blame at 1.4.0** (`git blame --line-porcelain`, Appendix A): Leandro 1,967 of 2,159 lines (`gstdccp.c` 457/560, `clientsrc` 389/406, `clientsink` 313/336, `serversrc` 378/391, `serversink` 430/466); largest others are Руслан Ижбулатов 73 (in `gstdccp.c`) and Tim-Philipp Müller 32 in total. Upstream files say "Copyright (C) <2007> Leandro Melo de Sales" (2007 is the copyright year; the two commits are 2008) and "GNU Library General Public License ... version 2 ... or (at your option) any later version". |

Sum check at the revision-1 baseline `1b37d38fa` (586 commits): 343 + 144 + 33 + 6 + 58 + 1 + 1 = 586.

**Provenance of the GStreamer plugin.** The plugin's first commit in this
repository is `b4f9ea266` (Wendell, 2 Jul 2015, "Adding first version of the
GST-PLUGIN-GMTP"). After renaming `dccp`->`gmtp`, its five element files match
the upstream `gst-plugins-bad` 1.4.0 `gst/dccp` files on 100% of their
significant lines, so it is a renaming import of LGPL code that already lived in
GStreamer, not original work by Wendell. At the current head the same files
still match upstream on 5.1% (`gstgmtp.c`), 28.3%, 31.8%, 27.0% and 25.2% of
their significant lines (9 + 51 + 49 + 44 + 54 = 207 lines; table in Appendix A).
The 14 figure is a path-history count (tree-wide edits included) and is not the
same as the holders of the surviving lines. Attributing each of those 207
significant lines to the blame author of the matching upstream line (majority
author if a line occurs more than once; Appendix A) gives **Leandro 185
(89.4%)**, Stefan Kost 17 (8.2%), Tim-Philipp Müller 4 (1.9%) and Vincent
Penquerc'h 1 (0.5%): four authors, three of them third parties, 22 lines in
total. The other ten path-history authors have no surviving matching line.
Upstream's licence is LGPL-2.0-or-later. This is exact-line attribution, not
proof of copyright; the 2008 ownership of your own lines, in view of any
employer or institution, is a question for the lawyer, as this section already
explains for art. 4; and those upstream commits were made under the LGPL, so
the copies remain LGPL. Wendell's 2015-2020 modifications may carry a further
copyright of his.

**Missing upstream notices in DCCP-derived MCC files.** `mcc/mcc_input.c` is
40.9% DCCP raw (40.2% DCCP-unique) but its header says only "Author: wendell";
no Linux copyright or licence text. `mcc/mcc_proto.c` has the Aberdeen and
Carvalho de Melo copyrights but no licence text; `mcc.h` credits only Wendell
(5 significant lines, 40.0%, tagged `GPL-2.0-or-later`). Under Brazilian law
the author keeps the right to claim paternity of a program ([S42], art. 2 §1).
Restoring the upstream copyright notices on these files is a follow-up in §6.3.
The "Gerrit Renker" credit rests on one in-code comment and is an inference.

**Employer and institution rights (questions, not conclusions).** Brazilian
software law gives the rights to the employer, contracting party or public body
for programs developed under a contract or role that covers research and
development, and applies the same rule to scholarship holders and interns
([S42], art. 4 and art. 4 §3). Art. 4 §2 does the opposite for a program
generated without relation to the contract and without using the employer's
resources, information, installations or equipment: those rights belong to the
employee, contractor or public servant. That fact pattern is likely to decide
the UFAL question for Wendell's, Mario's and your own earlier work, together
with Lei 10.973/2004 (the Innovation Law), which governs the innovation office
(NIT) and intellectual property of public science and technology institutions
([S53], arts. 11 and 16). These are questions for UFAL's NIT and a lawyer; they
cannot be answered from git.

### 3.3 Linux/DCCP lineage by component

Output of the scan (full table in Appendix A; commands there). "DCCP raw" and
"DCCP-unique" are shares of **significant lines** (see §2), not of files.
`sctp` and `tipc` are the noise-floor controls.

| Component | Files | LoC | DCCP raw | DCCP-unique | sctp / tipc floor | Copyright situation | Relicensable by Leandro alone? |
| --- | ---: | ---: | ---: | ---: | --- | --- | --- |
| G1 `mcc/` + `mcc.h` (GMTP-MCC = TFRC/CCID3) | 9 | 1,861 | **84.4%** | **83.8%** | 0.1% / 0.1% | Waikato, Aberdeen, Conectiva, Lulea, Linux authors + UFAL adaptation; "GPL v2 or later" in 6 of the 9 files | On this evidence, no: replace by a clean-room implementation from RFC 5348, or stay GPL. `mcc_equation.c` is 98.8% DCCP-like. |
| G2 socket core (`input.c`, `output.c`, `timer.c`, `minisocks.c`, `sockopt.c`, `host/ipv4.c`, `host/proto.c`, `gmtp.h`, `gmtp_compat.h`) | 9 | 6,172 | **35.5%** (25.4-44.2% per file) | **18.6%** (3.1-28.4% per file) | 8.0% / 4.9% | Structure and idioms follow `net/dccp`; Linux contributors hold copyright in the shared parts; GMTP-specific logic by Wendell | Treat as a derivative of Linux DCCP: the raw share overstates it (noise floor 4.9-8.0%) but the DCCP-unique share (18.6%) plus the structural identity keep the conclusion. Report as **a range, 18.6% (unique) to 35.5% (raw)**. |
| G4 `gmtp-inter/` (relay, UCC) | 12 | 3,772 | 1.7% | 0.5% | 0.7% / 0.8% | Written for GMTP by Wendell, **with 2015 contributions by Mario Menezes** (`ucc.c`, `hash-inter.*`, `gmtp-inter.*`, `build.c`, `input-inter.c`); uses Linux kernel APIs throughout | Not alone: needs written consent from **both** Wendell and Mario (and UFAL if it holds rights). No third-party text found. |
| G5 hash tables (`hash/`, `hash.h`, `gmtp_hashtables.*`) | 8 | 1,360 | 3.7% | 0.5% | 2.7% / 3.2% | Wendell and Mario Menezes | Not alone: consent from both. Raw score is **at noise level**. |
| G6 GStreamer plugin (`app/gstreamer/gst-plugin-gmtp/src/gstgmtp*.c`) | 5 element files | n/a (not in the `gmtp/` scan) | n/a | n/a | n/a | Renamed import of the LGPL-2.0-or-later upstream `gst/dccp` plugin (100% at `b4f9ea266`; 5.1-31.8% at head). Path history: 14 authors. Of 207 surviving matching significant lines: Leandro 185 (89.4%), Stefan Kost 17, Tim-Philipp Müller 4, Vincent Penquerc'h 1 | On this evidence a new licence needs consent from those three authors, replacement of the ~22 lines, or a rewrite, plus confirmation of Leandro's own 2008 rights; a full clean-room rewrite is the most expensive option. See §3.2 and §4.5. |

Header lineage (`--patch-headers`, Appendix A): `include/uapi/linux/gmtp.h`
(375 lines, 143 significant) 18.2% raw and 18.2% DCCP-unique;
`include/linux/gmtp.h` (411 lines, 184 significant) 37.0% raw and 32.1%
DCCP-unique. (Revision 1 quoted 17% and 36% with the older normalisation that
counted guard lines.) Both are untagged. The `gmtp/ns3/net/gmtp/` copies
(`gmtp.h`, `ipv4.c`, `proto.c`) are separate files that differ from the host
files and score 27.6%, 43.6% and 35.6% raw; they are excluded from the totals.

Scope: `gmtp/` has 41 regular `.c`/`.h` files: 35 under `common`, 3 under `host`
(`gmtp.h`, `ipv4.c`, `proto.c`; every other file under `host/net/gmtp` is a
symlink into `common`) and 3 under `ns3`. The scan reports **38 C source and
header files** (common + host, ns3 copies excluded). `common/net/gmtp/hash.h`
has no significant lines (14 lines, an include wrapper) and is listed with
`n/a`.

Consequence for the shared core (#61, "extract the portable core from
`gmtp/common`"): on this evidence extraction of G1 and G2 **inherits GPL and the
third-party copyrights**, whatever the target licence says. Extraction of G4 and
G5 inherits the authors' rights and needs their consent. The protocol itself
(wire layout, state machine, MCC/UCC behaviour as described in the thesis,
papers and the spec being written in #62) is not protected by copyright;
Brazilian law also says that similarity forced by functional characteristics,
technical rules or a limited number of ways to express an idea is not an
infringement ([S42], art. 6 III). So a **new** implementation written from the
spec can carry any licence you choose, if it is genuinely independent of the
Linux-derived expression.

## 4. How the licences interact with each target

### 4.1 Apple (macOS, iOS, iPadOS, tvOS)

**Background (2010-2013).**

* In May 2010 the FSF told Apple that distributing GPLv2 software through the
  App Store breaks GPLv2 section 6 ("You may not impose any further
  restrictions on the recipients' exercise of the rights granted herein"),
  because the App Store terms of service impose "Usage Rules" (acceptance of
  the terms, a device limit) on every product, whatever its own licence
  ([S1], [S2]). The FSF states the analysis "would apply to all versions of the
  GNU GPL and AGPL" ([S2]).
* Apple removed the GNU Go port instead of changing its terms ([S1], [S3],
  [S8]). In January 2011 VLC for iOS was removed after Rémi
  Denis-Courmont, a VLC copyright holder, complained ([S4]).
* VLC returned in July 2013 as a rewrite licensed under **both MPL-2.0 and
  GPLv2-or-later**, and VideoLAN said "The MPLv2 is applicable for distribution
  on the App Store"; it also noted that it had "worked hard with all major
  copyright holders" ([S5], [S6], [S7]). Its engine libraries (MobileVLCKit)
  are LGPL-2.1-or-later "which allows you to build your own playback
  applications" ([S6]).
* Ars Technica (2010) quoted the FSF's own point: a **sole author** of GPL code
  can dual-license it for the App Store; a developer who uses *someone else's*
  GPL code cannot ([S3]). Signal publishes its iOS app under AGPL-3.0 and ships
  it on the App Store ([S9]); that is the copyright holder distributing its
  own code, not a ruling on third-party code.

**The terms in force in 2026 (read on 2 Dec 2026).** The Apple Developer Program
License Agreement (DPLA) is public as a PDF; no login is needed ([S47]).

* **FOSS clause.** The DPLA defines "FOSS" as software whose terms require
  source disclosure, derivative-work licensing or free redistribution, "including
  without limitation software distributed under the GNU General Public License
  or GNU Lesser/Library GPL", and says in section 3.3.4(A)(v): "If Your
  Application or Your Corresponding Product includes any FOSS, You agree to
  comply with all applicable FOSS licensing terms. You also agree not to use any
  FOSS in the development of Your Application ... in such a way that would cause
  the non-FOSS portions of the Apple Software to be subject to any FOSS licensing
  terms or obligations" ([S47]). Apple therefore contemplates FOSS inside
  apps, but it puts the duty to comply with the FOSS licence on the developer
  and does not waive any of its own rules for FOSS apps.
* **Mandatory minimum EULA terms.** For apps distributed under Schedule 1
  (free) the developer may supply its own EULA, but it "must include and may not
  be inconsistent with the minimum terms" of Exhibit B (Schedule 1, section 3.2).
  Exhibit B requires that the EULA "may not provide for usage rules for Licensed
  Applications that are in conflict with the Apple Media Services Terms and
  Conditions" (section 1) and that the end-user licence be "limited to a
  non-transferable license to use the Licensed Application on any Apple-branded
  Products that the end-user owns or controls and as permitted by the Usage
  Rules" (section 2). If no EULA is supplied, Apple's standard EULA applies
  ([S47], Schedule 1 section 3.2).
* **Standard EULA.** It still limits the licence to a non-transferable use
  licence "as permitted by the Usage Rules" and bars copying, modification,
  derivative works and reverse engineering "except ... to the extent as may be
  permitted by the licensing terms governing use of any open-sourced components
  included with the Licensed Application" ([S10]). That carve-out is the one place
  where Apple's own text defers to open-source terms.
* **Usage Rules.** Section F of the Apple Media Services Terms (last updated 14
  Sep 2026) lists "Services and Content Usage Rules" that apply to Apps as
  defined there: for example up to ten devices (five computers) signed in per
  Apple Account, content from up to five Apple Accounts per device, an
  Enterprise rule for shared devices, "You may not tamper with or circumvent any
  security technology included with the Services or Content" and "You may access
  our Services only using Apple's software, and may not modify or use modified
  versions of such software" ([S48]). The DPLA also has Apple add its FairPlay
  "Security Solution" to every Licensed Application (Schedule 1, preparing copies
  for download) and requires the developer not to create code that would
  "disable, hack or otherwise interfere with the Security Solution ... or enable
  others to do so" (section 3.2(e)) ([S47]).

**How this bears on GPLv2 section 6 and AGPLv3 section 10.** GPLv2 section 6
says the recipient receives a licence from the original licensor and "You may
not impose any further restrictions on the recipients' exercise of the rights
granted herein" ([S11]); AGPLv3 section 10 says "You may not impose any further
restrictions on the exercise of the rights granted or affirmed under this
License" ([S12]). The FSF reading is that a mandatory EULA scope (non-transferable,
Apple devices, Usage Rules), plus device and account limits and the FairPlay
wrapper, are such restrictions on a recipient's rights to copy and redistribute
the app binary. On the 2026 texts, **the structure that triggered the FSF's
2010 objection is still there**: Exhibit B's mandatory scope and no-conflict
rule, the Usage Rules, and the FairPlay wrapper. What has changed is that the
DPLA now names FOSS and makes compliance the developer's responsibility, and the
Standard EULA keeps an open-source carve-out. Neither says that Apple waives
the Usage Rules for FOSS apps. I found no ruling and no public statement from
Apple on the question; the practical risk (a complaint from a copyright holder
leads to removal, as for GNU Go and VLC) has not been publicly resolved. The
conclusion of revision 1 therefore stands, but now rests on the terms in force
in 2026 and not only on the FSF's 2010 position.

**Result.** On this evidence GPL-2.0-only and AGPL-3.0, and with caveats LGPL,
are risky or unavailable for an App Store library that third parties embed, and
for an app whose code has several copyright holders. MPL-2.0, Apache-2.0, BSD and
MIT are the options with a public precedent or no known conflict (Apache-2.0 has
no "no further restrictions" clause and allows additional terms for modifications
and for the user's use, [S28]). A sole copyright holder can always dual-license
their own code for the App Store ([S3]).

### 4.2 Android and Google Play

* **Google Play Developer Distribution Agreement (DDA), effective 15 Sep 2025**
  ([S49], public, no login). Relevant clauses:
  * Section 5.3: "You grant to the user a nonexclusive, worldwide, and perpetual
    license to perform, modify color of, or add themes to, your Product icons,
    display ... and use the Product", including family-group sharing under
    "reasonable limits designed to prevent abuse". "If You choose, You may
    include a separate end user license agreement ('EULA') in Your Product that
    will govern the user's rights to the Product, but, to the extent that EULA
    conflicts with this Agreement, this Agreement will supersede the EULA."
  * Section 5.1: the developer authorises Google to reproduce, perform, display,
    analyze and use the Product for operating and marketing Google Play,
    hosting and compliance checks; section 4.4: Google obtains no other right,
    title or interest from the developer.
  * Section 4.1: Products must adhere to the Developer Program Policies (not
    analysed here); section 8.3: Google may remove, suspend or disable
    Products.
  * The text I read contains **no equivalent of Apple's Usage Rules** (no
    mandatory EULA scope, no device limit, no restriction on a user's copying,
    modifying or redistributing the Product) and **no FOSS clause**.
* **Assessment.** The DDA does not add restrictions comparable to Apple's Usage
  Rules. Residual points for the lawyer: the supersession clause in §5.3 if a
  GPL/AGPL "EULA" were ever to conflict with the DDA; family-sharing limits for
  paid Products; and the Developer Program Policies, which I did not review.
* **Play App Signing.** Google "manages and protects your app's signing key" and
  signs the APKs it distributes; after enrolment "you cannot retrieve a copy of
  your app's signing key", although a developer may supply its own key ([S50]).
  GPLv2 has no installation-information duty (it asks for the "scripts used to
  control compilation and installation of the executable" with the source,
  [S11]). GPLv3 and AGPLv3 do: for a "User Product" the conveyor must give
  "Installation Information", i.e. the "methods, procedures, authorization keys,
  or other information required to install and execute modified versions", such
  that "the continued functioning of the modified object code is in no case
  prevented or interfered with solely because modification has been made"
  ([S12], section 6; see also [S14], Tivoization).
* **Sideloading and developer verification.** A user can build and install a
  modified app signed with their own key, so Android has so far kept the
  installation path open. But **Android developer verification** is now live:
  since 30 Sep 2026 in Brazil, Indonesia, Singapore and Thailand, installs from
  Google Play and six other stores on certified devices require the app to be
  registered by a verified developer, and the global rollout begins in January
  2027 ([S52], which names Google Play, Galaxy Store, Honor, Oppo, Xiaomi,
  Transsion and Vivo). Unregistered apps can still be installed with the Android
  Debug Bridge ([S56]), or with an "advanced flow": enable developer options, confirm
  the choice, restart and reauthenticate, wait 24 hours, then choose to keep
  the setting for seven days or indefinitely ([S57], [S58]). Whether that friction satisfies the
  "in no case prevented or interfered with" test for an AGPL/GPLv3 app on a
  certified phone is an open question I cannot answer; it applies to option O1
  (AGPL-3.0) and not to GPL-2.0-only or to the Apache-2.0 option of O3a.
* AOSP's own policy: Apache-2.0 is preferred; for user-space software Google
  prefers Apache, BSD or MIT "over other licenses such as the GNU Lesser General
  Public License", because device makers ship static system images and the LGPL
  requires re-linking, modification and reverse engineering rights ([S26]).
  This is a stated preference with case-by-case exceptions, not a prohibition.
  The Linux kernel patches remain GPLv2 ([S26]).
* Kernel work for #87 (GKI/vendor modules): a module that uses
  `EXPORT_SYMBOL_GPL` symbols must declare a GPL-compatible `MODULE_LICENSE`;
  "Proprietary" modules taint the kernel and are refused those symbols ([S15]).
  A GMTP vendor module therefore has to be GPL-2.0-compatible, which the
  recommended dual licence is.
* I found no public enforcement precedent for Google Play comparable to the App
  Store case. Microsoft Store, F-Droid and Linux distribution policies were not
  analysed (§7).

### 4.3 Embedded and RTOS stacks

| Stack | Licence | What it means for GMTP |
| --- | --- | --- |
| Zephyr | Apache-2.0 ([S16], [S19]) | The charter (section 14) says all new inbound code is Apache-2.0 with a DCO sign-off and all outbound code is Apache-2.0; an alternative inbound or outbound licence "on an exception basis" needs "a two-thirds vote of the entire Governing Board **and by the Linux Foundation**" ([S16]). Code from other licences needs Governing Board approval ([S17]). For external **modules**, Zephyr's main licence files "shall be added ... only if they exist as part of the external project, and they contain a permissive OSI-compliant license", and "individual license headers in module source files supersede the main license" ([S18]); that is a rule about main licence files, not an admission test for the default `west.yml`. GMTP is therefore an **out-of-tree module** unless the contribution is Apache-2.0 (for example the Apache option of a dual licence, to be confirmed with `licensing@zephyrproject.org`). |
| Apache NuttX | Apache-2.0 ([S20]) | Same direction as Zephyr; an Apache Software Foundation project, whose policy lists "GNU GPL 1, 2, 3" in Category X (not allowed in ASF products) ([S27]). |
| FreeRTOS kernel | MIT ([S21]) | GPL code can be linked, but the whole firmware image then falls under the GPL. |
| lwIP | BSD-3-Clause ([S22]) | Same as FreeRTOS. |
| RIOT | LGPL-2.1 ([S23]) | LGPL-2.1 is compatible with GPLv2 ([S13]). LGPL-2.1 section 3 lets a recipient apply the ordinary GNU GPL to a copy (GPLv2 or later), so LGPL-2.1 code can also be combined with GPLv3 and AGPLv3 code, with the whole combination then under that licence; verify per file because a file's own header may differ. |
| FreeBSD | BSD-2-Clause preferred ([S24], [S25]) | "GPL, APSL, CDDL, etc, licensed software must not be compiled into the static GENERIC kernel", but "Code with these licenses may be used in pre-compiled modules, however" ([S24]). A GPL `gmtp.ko` out of tree or as a module is acceptable; in-tree code in the static kernel needs a BSD-like licence; Apache-2.0 needs Core Team approval and is approved only for named components such as LLVM ([S24]). |

Two facts decide the embedded case:

1. The FSF says Apache-2.0 "is not compatible with GPL version 2" (patent
   termination and indemnification terms) but is compatible with GPLv3 ([S13]).
   A firmware image that links Zephyr or NuttX (Apache-2.0) and GMTP code under
   **GPL-2.0-only** therefore cannot satisfy both licences on the FSF's reading.
   With **AGPL-3.0-only** it can, and the whole firmware is then conveyed
   under AGPL-3.0; AGPLv3 also brings the "User Product" installation-information
   duty (FSF Tivoization entry, [S14]). FreeRTOS (MIT) and lwIP (BSD) images
   are in the same position as Zephyr in one respect only: the whole image
   falls under the copyleft licence of the GMTP code (GPL-2.0-only works for
   them; there is no Apache-2.0 conflict). Firmware vendors normally refuse
   either outcome.
2. For static RTOS images, "linking" is the norm, so copyleft reaches the whole
   product; weak-copyleft (LGPL) has the re-link problem Google describes
   ([S26]).

### 4.4 Windows

* **User space (`libgmtp`, service, raw-IP):** no platform restriction found;
  ordinary licence duties apply. Anyone who wants to embed the library in a
  closed-source Windows app needs a permissive or weak-copyleft licence.
* **Kernel driver (WSK, WFP, NDIS):** Windows will not load a new kernel-mode
  driver unless it is signed through the Microsoft Hardware Dev Center; an
  **EV code-signing certificate** is required to open the account;
  production drivers are submitted with HLK test logs, while attestation signing
  is for testing scenarios ([S29], [S30], [S31]). The EV certificate is a
  purchase and needs your approval and a cost forecast (see epic #58).
* **Precedent for GPL on Windows drivers:** OpenVPN's `tap-windows6` driver is
  GPLv2 and states that GPLv2 "does not extend to any code contained in or
  derived from the WDK", treating WDK code under the section 3 system-library
  exception ([S32]). WinFsp is GPLv3 with a FLOSS exception ([S33]). GPLv2
  section 3 itself carves out "anything that is normally distributed ... with
  the major components (compiler, kernel, and so on) of the operating system"
  ([S11], [S14]). A GPL-only GMTP driver is therefore workable on this
  precedent, but the WDK statement needs lawyer sign-off; under the recommended
  dual licence the driver can use the Apache-2.0 option and avoid the
  question.

### 4.5 GStreamer

* GStreamer is LGPL so that everyone can build applications under licences of
  their choice. It does not accept GPL code in its own plugin modules: plugins
  written from scratch must be LGPL (BSD/MIT only for old code; dual licences
  are accepted if one option is LGPL), and it recommends that application
  authors choose licences that allow non-GPL plugins ([S34]).
* The FSF FAQ says that a program which dynamically links plug-ins and shares
  data structures with them forms one combined program ([S14], GPLPlugins).
  Applying that by analogy to the AGPL, an AGPL plugin loaded into a
  proprietary application is a licensing problem for that application, and any
  application that ships the plugin must itself be AGPL-compatible.
* GStreamer's known plugin licence strings (`known_licenses` in `gstplugin.c`)
  include `"LGPL"`, `"GPL"`, `"MPL"`, **`"MPL-2.0"`**, `"BSD"`, `"MIT/X11"`,
  `"0BSD"`, `"Apache 2.0"` (documented "Since: 1.22") and `"Proprietary"`;
  `"AGPL"` is not in the list (see §3.1 item 6). On `main` an unknown string only
  logs a warning ("We still want to load the plugin"); older loaders refuse to
  load it ([S35], [S36]). A plugin with `GST_LICENSE "Apache 2.0"` or
  `"MPL-2.0"` is therefore loadable on GStreamer 1.22+ without a warning.
* **Lineage and consequences.** The first plugin sources (July 2015, commit
  `b4f9ea266`) carry the 2007 header "Copyright (C) 2007 Leandro Melo de Sales
  ... GNU Library General Public License ... version 2 or (at your option) any
  later version", and they are a renaming import of upstream `gst-plugins-bad`
  1.4 `gst/dccp` (100% line match after the rename; 25.2-31.8% of the lines of
  four of the five files, and 5.1% of `gstgmtp.c`, still match at head; §3.2,
  Appendix A). The plugin started as LGPL-2.0-or-later and was relabelled
  AGPL-3.0-only on 2 Dec 2026. The path history has 14 commit authors, including
  two commits by you (21 Aug 2008 and 20 Nov 2008). Blame on the surviving
  matching lines is narrower: **185 of 207 (89.4%) are yours**, plus 22 lines
  by Stefan Kost, Tim-Philipp Müller and Vincent Penquerc'h (§3.2, Appendix A).
  On this evidence:
  * the relabel to AGPL was only possible for lines that you alone own;
    LGPL-2.0-or-later lets a recipient convert to a GNU GPL version, not
    obviously to the AGPL, so the relabel should be confirmed by the lawyer,
    together with your own 2008 ownership in view of any employer or institution;
  * the existing plugin code can keep **LGPL-2.0-or-later** (or a licence the
    LGPL lets it convert to). A change to `GPL-2.0-only OR Apache-2.0` needs
    **consent from those three authors, or targeted replacement of the ~22
    lines**, plus confirmation of your own rights and of any copyright of
    Wendell's in his 2015-2020 modifications;
  * a full clean-room rewrite from the GStreamer plugin API and the GMTP spec
    remains available, but it is the most expensive option, not the first one.

### 4.6 Linux kernel and PREEMPT_RT

* The kernel is GPL-2.0-only with the Linux-syscall-note for UAPI headers; a
  file may be dual licensed with a permissive licence, and the kernel's
  documentation shows `GPL-2.0 OR Apache-2.0` as an example, with
  `LICENSES/dual/Apache-2.0` available "only to dual license" ([S15]).
* On the FSF's reading, AGPL-3.0-only cannot be combined with GPLv2-only code
  ([S13]), and Apache-2.0 alone cannot either. So any code that must be built **into the kernel module
  and into user space or firmware** (the shared core of #60) must be GPL-2.0
  compatible *and* usable outside the kernel: dual `GPL-2.0-only OR <permissive>`
  or a GPL-compatible permissive licence (BSD-2-Clause, MIT).
* Upstreaming note: Linux removed the DCCP socket in v6.16 (commit
  `2a63dd0edf38`, [S46]); GMTP's DCCP-derived kernel code can only go into the
  kernel as GPL-2.0.

### 4.7 Browser and npm (`app/web/`)

* No platform licence restriction applies to code that runs in a browser. The
  issue is the licence of what is served and distributed: AGPL-3.0 section 13
  makes a site that serves a **modified** version to users over a network offer
  its source, which every embedder of the codec would inherit, and
  bundlers/minifiers make notice and source duties hard to meet. GPL-2.0-only
  JavaScript bundled with Apache-2.0 or MIT dependencies runs into the same
  GPLv2/Apache-2.0 incompatibility as firmware ([S13]).
* `app/web/src/gmtp-wire.mjs` is meant to stay byte-identical to the C core
  (§3.1 item 7). A licence for the codec that differs from the licence of the
  core it mirrors would fork the wire layer, which is a further reason to put
  both under the same dual licence (D2).

## 5. Options

Notation in the matrix, applied with one rule to every cell: **OK** = no known
conflict; **Cond.** = legally possible, but only with a stated cost, risk or
extra step; **No** = ruled out by (i) the licence text, (ii) the platform's or
project's written policy with no routine way around it, or (iii) a credible
public enforcement precedent, even if the platform has not written a ban (the
Apple cells for O1 and O2 rest on the FSF's reading and the GNU Go / VLC
precedents, not on a written Apple policy that names GPL). An exception that
needs a third party's discretionary approval (for example Zephyr's two-thirds
Board vote and Linux Foundation approval) counts as No. A stated preference,
or a residual confirmation that does not change the inbound licence, does not.

| ID | Option | Corresponds to |
| --- | --- | --- |
| **O1** | Status quo of 2 Dec 2026: kernel GPL-2.0-only, all user space AGPL-3.0-only | `LICENSE` today |
| **O2** | GPL-2.0-only everywhere (new `core/` and `lib/` too) | issue option (a), the #60 default |
| **O3a** | Tiered. Kernel code stays GPL-2.0; new original `core/`, `hal/`, `transport/udp`, `libgmtp`, `relayd`, ports, browser codec under `GPL-2.0-only OR Apache-2.0`; `gst/` needs consent from three upstream authors, replacement of ~22 lines, or a rewrite | issue option (b), Apache variant. **Recommended** |
| **O3b** | As O3a with `GPL-2.0-only OR BSD-2-Clause` (or MIT) | issue option (b), BSD variant |
| **O3c** | New code `Apache-2.0` only (no GPL option) | variant to avoid: not usable in the kernel module |
| **O4** | LGPL-2.1-or-later for `libgmtp`/core, GPL-2.0 kernel | issue option (c) |
| **O5** | MPL-2.0 (with GPL secondary-licence compatibility) for core/lib | VLC-for-iOS model |

### 5.1 What each option means

**O1 (status quo).** Simple and strongly reciprocal, but:
(i) AGPL-3.0-only code cannot be linked with GPL-2.0-only kernel code ([S13]), so
the shared-core architecture would need two separate code bases (and the new
browser wire codec, which must mirror the core byte for byte, would sit on the
wrong side of that line);
(ii) the FSF applies its App Store position to AGPL ([S2]) and the 2026 Apple
terms still contain the structure it objected to (§4.1);
(iii) Zephyr/NuttX firmware would become AGPL ([S13], [S14]);
(iv) GStreamer will not take it and proprietary apps that load the plugin would
have to become AGPL-compatible ([S34], [S14]);
(v) `app/ns-3-dce`, `app/c` and any file that includes GPL-2.0-or-later headers
need fixing (§3.1). The relicense to AGPL was possible only for code that
Leandro solely owns. The plugin descends from LGPL upstream code; most of the
surviving matching lines are Leandro's 2008 work, plus about 22 lines by three
third parties and any copyright of Wendell's in later modifications (§4.5), so
that part of the relabel needs the lawyer's confirmation.

**O2 (GPL-2.0-only everywhere).** Technically clean for the kernel and Linux,
FreeBSD (as a module), Windows (with the WDK statement) and PREEMPT_RT. But it
runs into the App Store terms for third-party embedders ([S1], [S2], [S47]),
makes Zephyr and NuttX combinations impossible on the FSF's reading ([S13]),
makes FreeRTOS/lwIP firmware GPL-2.0, runs against AOSP's stated preference
for Apache/BSD/MIT ([S26]) and fails GStreamer upstream guidance ([S34]). It
keeps GPL-2.0-only code even though some files are `GPL-2.0-or-later`; that is
not a conflict (or-later files combine into a GPL-2.0-only work), but it
discards the "or later" option those files carry.

**O3a (recommended).** Existing kernel code remains GPL (on this evidence it has
to). All **new** portable code is original and dual licensed. Recipients choose
GPL-2.0 (kernel module, GPL-2.0-only products) or Apache-2.0 (Apple, Android,
Zephyr, NuttX, Windows, proprietary or permissive apps). Reasons for Apache-2.0
over BSD/MIT: Zephyr requires Apache-2.0 for inbound code ([S16]); NuttX and AOSP
prefer it ([S20], [S26]); GStreamer recognises it as a licence string since 1.22
([S35]); it carries an explicit patent licence ([S28]); and the kernel accepts
it **as a dual** ([S15]). The patent grant is one reason, not the only one; the
matrix has an "express patent licence" row for it. Cost: the patent and NOTICE
provisions make Apache slightly heavier than BSD, and a permissive licence lets
others make closed forks (see §6 for the protections that remain). Because the
licence is dual, Apache-2.0's incompatibility with GPLv2 does not matter: kernel
builds use the GPL option. For `gst/`, the existing code can take the dual
licence after consent from Stefan Kost, Tim-Philipp Müller and Vincent
Penquerc'h or after replacement of the ~22 surviving third-party lines, plus
confirmation of your own 2008 rights (§4.5); a full clean-room rewrite is the
most expensive option. If upstream GStreamer inclusion is wanted the option
must carry an LGPL side (`LGPL-2.1-or-later OR Apache-2.0`).

**O3b (BSD-2-Clause or MIT instead).** Same structure and simplest text;
BSD-2-Clause is FreeBSD's preferred licence ([S24]) and BSD/MIT are GPL
compatible on their own ([S13] lists the BSD/MIT family as compatible with
GPLv2 and GPLv3), so a dual is optional. Downsides: no express patent
licence; Zephyr in-tree would need a Board and Linux Foundation exception
([S16]); NuttX/ASF prefers Apache for new code ([S20]).

**O3c (Apache-2.0-only).** Not recommended: on the FSF's reading Apache-2.0
alone cannot be combined with GPL-2.0-only kernel code ([S13]), and the kernel
accepts Apache only as one side of a dual ([S15]), which breaks the shared-core
goal.

**O4 (LGPL-2.1-or-later for the library).** Fits GStreamer ([S34]) and
desktop Linux. But Google's AOSP policy states concerns about LGPL for static
system images ([S26]); on iOS the re-link and "no further restriction"
conditions are contested ([S2]; VLC uses LGPL for its kit libraries but
publishes its app under MPL/GPL, [S6]); static linking into RTOS firmware drags
the combined-work and re-link duties into every product. It is a reasonable
desktop-only choice, a poor one for the "every platform" goal.

**O5 (MPL-2.0).** File-level copyleft that keeps improvements to GMTP files
open while allowing larger works; it is the licence VideoLAN used for the App
Store ([S5], [S7]), the MPL FAQ explains the GPL secondary-licence
compatibility ([S39]), and `"MPL-2.0"` is a known GStreamer licence string
([S35]). Downsides: Zephyr's inbound rule is Apache-2.0 ([S16]) and its module
rule asks for a "permissive OSI-compliant" **main licence file** when one exists
([S18]), so MPL-2.0 code does not go upstream into Zephyr without an exception;
AOSP/NuttX/ASF treat MPL as a weak-copyleft third-party licence rather than a
preferred one; and GStreamer upstream wants LGPL ([S34]). A good choice if
keeping copyleft on relay and UCC code matters more than embedded adoption (see
the mixed variant in §6).

### 5.2 Decision matrix

Rows are the targets in epic #58 plus the browser track; no weights are
applied, because the weights are your call.

| Criterion | O1 status quo | O2 GPL-2.0-only | O3a GPL OR Apache | O3b GPL OR BSD / BSD | O3c Apache-only | O4 LGPL-2.1+ | O5 MPL-2.0 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Shared core usable by kernel module and user space | **No** (AGPL vs GPLv2-only, [S13]) | OK | OK | OK | **No** (Apache-2.0 alone vs GPLv2, [S13], [S15]) | OK (LGPL-2.1 is GPLv2-compatible, [S13]) | Cond. (needs the GPL secondary-licence clause, [S39]) |
| Apple App Store: own and third-party apps | **No** (FSF reading and GNU Go / VLC precedent, [S1], [S2]; not a written Apple ban, [S47], [S48]) | **No** (same, [S1], [S2], [S47], [S48]) | OK (Apache option) | OK | OK | Cond. (contested, [S2], [S6]) | OK ([S5], [S7]) |
| Android apps via Google Play | Cond. (DDA adds no Usage Rules, [S49]; AGPL installation-information question with Play App Signing and developer verification, [S12], [S50], [S51]) | Cond. (DDA §5.3 supersession and Developer Program Policies not fully reviewed, [S49]) | OK | OK | OK | Cond. (re-link duties on APKs, [S26]) | OK |
| Android OEM images / AOSP userspace | Cond. (AOSP prefers Apache/BSD/MIT; a preference, not a ban, [S26]) | Cond. (same, [S26]) | OK ([S26]) | OK ([S26]) | OK | Cond. (AOSP names LGPL concerns, [S26]) | Cond. (weak copyleft; not a preferred AOSP licence, [S26]) |
| Zephyr / NuttX firmware image (GMTP out of tree) | Cond. (whole image becomes AGPL-3.0, [S13], [S14]) | **No** (GPLv2-only vs Apache-2.0, [S13]) | OK (Apache option) | OK (BSD is Apache-compatible) | OK | Cond. (re-link duty; LGPL-2.1 vs Apache-2.0 needs review) | OK |
| FreeRTOS / lwIP firmware image | Cond. (whole image becomes AGPL-3.0) | Cond. (whole image becomes GPL-2.0) | OK | OK | OK | Cond. (re-link duty, [S26]) | OK |
| Upstream or in-tree in Zephyr / NuttX | **No** (inbound must be Apache-2.0, [S16]; GPL is ASF Category X, [S27]) | **No** ([S16], [S27]) | Cond. (inbound under the Apache option is the routine path; whether a dual SPDX header is accepted without an exception is a residual confirmation with Zephyr, [S16]) | **No** (BSD is not Apache-2.0; in-tree needs a Board and Linux Foundation exception, [S16]) | OK ([S16]) | **No** ([S16]) | **No** ([S16], [S18]) |
| FreeBSD loadable module or user space | OK as module ([S24]) | OK as module ([S24]) | OK | OK (BSD preferred, [S24]) | OK | OK as module | OK |
| Windows user space | OK | OK | OK | OK | OK | OK | OK |
| Windows kernel driver (WDK) | Cond. (WDK statement, [S32]) | Cond. (WDK statement, [S32]) | OK (Apache option) | OK | OK | Cond. ([S32]) | OK |
| Browser / npm (`app/web`) | Cond. (AGPL §13 reaches every embedding site, [S12]) | Cond. (GPL-2.0-only vs Apache/MIT dependencies, [S13]) | OK | OK | OK | Cond. (bundling and re-link) | OK |
| GStreamer plugin loadable by GStreamer apps (licence string) | Cond. (`"AGPL"` unknown: warning on main, refused by older loaders, [S35], [S36]) | OK (`"GPL"` known; copyleft reaches the app, [S14]) | Cond. (`"Apache 2.0"` known only since 1.22, [S35]) | OK (`"BSD"`, `"MIT/X11"` known, [S35]) | Cond. (as O3a) | OK (`"LGPL"`) | OK (`"MPL-2.0"` known, [S35]) |
| Upstream inclusion in GStreamer's plugin modules | **No** ([S34]) | **No** ([S34]) | **No** as written (no LGPL option, [S34]); OK with the `LGPL-2.1-or-later OR Apache-2.0` variant | **No** (no LGPL option, [S34]) | **No** ([S34]) | OK ([S34]) | **No** (not LGPL, [S34]) |
| Express patent licence in the licence text | Yes (AGPL-3.0 §11, [S12]) | No (GPL-2.0 has none) | Yes via the Apache option (Apache-2.0 §3, [S28]); none under the GPL option | No | Yes ([S28]) | No (LGPL-2.1 has none) | Yes (MPL-2.0 §2.1(b), [S55]) |
| Reciprocity (protects against closed forks) | **High** (AGPL even over a network) | High | Low for new code, high for the legacy kernel code | Low | Low | Medium (library-level) | Medium (file-level) |
| Relicensing effort on existing code | None (already declared); `gst/` AGPL relabel still needs confirmation (§4.5) | None | No relicensing of G1/G2; clean-room or consent for new code; for `gst/`, consent of three authors or replacement of ~22 lines, then a rewrite only if needed (§6) | Same | Same | Same | Same |
| Legal complexity / need for lawyer | Medium (AGPL, ns-3, headers, installation information) | Low | Medium (provenance gate) | Medium | Medium | Medium | Medium |
| **Count of No** (13 target rows) | 4 | 4 | 1 | 2 | 2 | 1 | 2 |
| **Count of Cond.** (13 target rows) | 7 | 5 | 2 | 0 | 1 | 7 | 2 |

The counts cover the 13 target rows only; the four rows below them are
informational. With one rule applied everywhere, O1 and O2 each have 4 blocked
targets, O3a 1 (upstream GStreamer, which O3a unblocks with its LGPL variant),
O3b 2 (upstream GStreamer and Zephyr/NuttX in-tree), O4 1, O3c and O5 2. The
counts are shown for orientation only;
O3a and O3b are ahead of O5 on Android and embedded fit, and O5 is ahead on
reciprocity.

## 6. Recommendation

### 6.1 Proposed licence map (O3a)

SPDX expressions such as `GPL-2.0-only OR Apache-2.0` and `GPL-2.0 WITH
Linux-syscall-note` follow [S38].

| Path / component | Licence | Notes |
| --- | --- | --- |
| Legacy `gmtp/`, `app/kernel_modules/`, kernel registration patches | Unchanged: per-file `GPL-2.0-only` / `GPL-2.0-or-later` as the files already say; add the missing SPDX tags (rules in §6.3) | On this evidence cannot be relicensed without third-party consent (G1, G2) or the authors' consent (G4, G5). Keep `MODULE_LICENSE("GPL")`. |
| New Linux kernel adapter `os/linux/kernel/` (glue to `sk_buff`, timers, netfilter) | `GPL-2.0-only` | Kernel-API code; fine as is. |
| `core/`, `hal/`, `transport/udp/` | `GPL-2.0-only OR Apache-2.0` | Only after the provenance gate (§6.2). |
| `lib/libgmtp/`, `relayd/`, `os/{windows,freebsd,apple,android,zephyr,embedded}/` user-space and port code, `tests/`, demos | `GPL-2.0-only OR Apache-2.0` | Windows kernel driver, FreeBSD KLD follow their OS rules (§4). |
| `app/web/` (browser codec, gateway, transports, examples) | Wire codec `src/gmtp-wire.mjs` and anything that mirrors the core: `GPL-2.0-only OR Apache-2.0` once relicensed or rewritten from the spec (today `AGPL-3.0-only`); examples and docs can follow | The current AGPL file has to be relicensed by its authors or rewritten (D2). `package.json` `"license"` then becomes an SPDX expression. |
| `gst/` (existing plugin code, `app/gstreamer/gst-plugin-gmtp`) | Keep `LGPL-2.0-or-later` (the upstream and 2007 header licence), or a licence LGPL allows converting to, until one of the steps below is done | Set `GST_LICENSE` to `"LGPL"`. Most surviving matching lines are Leandro's; about 22 lines are by three third parties (§4.5). |
| `gst/` after consent from Stefan Kost, Tim-Philipp Müller and Vincent Penquerc'h, or after targeted replacement of those ~22 lines | Then `GPL-2.0-only OR Apache-2.0` is available, subject to confirmation of Leandro's 2008 rights and of any copyright of Wendell's | Preferred route to the dual licence. Outreach needs your approval; no contact made. |
| `gst/` (clean-room rewrite, the most expensive option) | `GPL-2.0-only OR Apache-2.0`; or `LGPL-2.1-or-later OR Apache-2.0` if you want upstream GStreamer | Use only if consent and targeted replacement are not available. Set `GST_LICENSE` to a known string (`"Apache 2.0"`, `"MPL-2.0"` or `"LGPL"`). |
| Wire-format constants in the spec (#62) and public headers | Defined from the spec, same licence as `core/` | Do **not** include `uapi/linux/gmtp.h` or `app/include/gmtp.h` from permissive code. |
| `app/ns-3-dce` (= `app/c`), `app/vm-wendell`, experiment tooling | Review per file; GPL-2.0-only/-or-later where it links ns-3 | ns-3 is GPLv2 ([S37]); 21 `.cc` files have no SPDX tag. |
| `app/openwrt/luci/extjs4` | Third-party Ext JS snapshot, "GPL 3.0" per its `license.txt`; leave unchanged and name the licence in `LICENSE` | Review before shipping inside GPL-2.0-only products ([S13]). |
| `docs/` (specs, ADRs, platform docs) | Keep as today; optional `CC-BY-4.0` for new docs (Zephyr's choice for docs, [S16]) | Papers under `docs/` stay with their authors. |

Mixed variant (your call): relay and UCC logic (G4) are the research novelty. If
reciprocity matters more than embedded adoption for that part, keep it under
`MPL-2.0` or GPL and keep only the wire codec, state machine and transport
permissive. This reduces what third parties can close up, at the cost of the
Zephyr/AOSP fit for the relay.

### 6.2 Provenance gate for anything placed under `core/` (needed for O3)

1. **Spec first.** GMTP-CRO writes the behaviour and wire spec (#62, ADR #60)
   from the thesis, the papers, RFC 4340 (DCCP), RFC 5348 (TFRC) and
   observed behaviour (packet captures), not by transcribing Linux-derived
   code. RFC code components are available under the Revised BSD licence
   ([S45]); RFC 5348 text is the reference for the MCC equation ([S44]). Lookup
   tables are generated from the formula, not copied from `mcc_equation.c`.
2. **Independent implementation.** Implementers (GMTP-CTO) work from the spec and
   the HAL contract and do not paste from `gmtp/` G1/G2 files (nor from the
   GStreamer plugin sources, for `gst/`). Both are AI agents that have read the
   repository, so independence cannot be proven by separation of people.
   Mitigations: a per-file provenance note (spec section it implements), the
   similarity scan in CI against Linux `net/dccp` and upstream `gst/dccp` (reuse
   `licensing-lineage-scan.py` logic with a lower threshold for new code), and
   human review of any hit.
3. **G4/G5 reuse only with consent.** Reusing relay, UCC or hash-table logic
   from `gmtp-inter/` and `hash/` needs a written relicensing grant from the
   copyright holders (Wendell, **Mario Menezes for both the hash tables and parts
   of the relay/UCC code**, UFAL if applicable). I have not contacted anyone;
   outreach needs your explicit approval.
4. **Inbound policy.** SPDX tag on every new file
   (`GPL-2.0-only OR Apache-2.0`), DCO sign-off ([S40]) and the REUSE
   specification ([S41]) checked in CI; copyright lines name the actual author.
5. **Human authorship.** A growing share of the code in this repository,
   including `app/web/`, was produced with AI agents under your account, and git
   does not record which parts. The US Copyright Office concluded in January
   2025 that prompts alone do not give enough control over expression to
   establish human authorship ([S43]); the position in Brazil was not
   researched. Material without a human author may not be copyrightable, which
   weakens any licence on it. A lawyer should advise on documenting human
   selection, review and arrangement.
6. **Lawyer review** of the finished map before the first release (cost
   forecast and your approval first).

### 6.3 Immediate follow-ups after your decision (not done in this PR)

* Record the decision on #60 and remove `needs-decision`.
* One housekeeping PR: SPDX tags for the 26 untagged files and the six
  registration headers, with these rules:
  * kernel files with "GPL v2 or later" text (six MCC files): `GPL-2.0-or-later`,
    as the text states;
  * **the 20 files with no licence statement at all** (`gmtp-inter/*`, `hash/*`,
    `gmtp_hashtables.*`, `mcc_input.c`, `mcc_proto.c`): propose `GPL-2.0-only`,
    matching `MODULE_LICENSE("GPL")` and linkage with the GPL kernel; this is a
    labelling act over code written by Wendell and Mario that the lawyer should
    confirm, because "the 'or later' the text states" gives no answer for files
    with no text;
  * UAPI headers: `GPL-2.0 WITH Linux-syscall-note`, per [S15];
  * **restore upstream copyright notices** on DCCP/CCID3-derived files that lack
    them (`mcc/mcc_input.c`, `mcc.h`, `mcc/mcc_proto.c`, and the header of any
    file the scan shows as DCCP-like), and label the "Gerrit Renker" credit as
    inferred until confirmed from the upstream history;
  * fix the `LICENSE` wording for `app/ns-3-dce`/`app/c`, name Ext JS's GPL 3.0,
    add `app/web`, and decide the plugin's `GST_LICENSE`.
* Add a trademark policy for the name and logo "GMTP" (a permissive licence
  does not grant trademark rights; Apache-2.0 expressly does not).
* Update docs/platforms licence sections (#75, #84, #89, #94, #100, #104, #111).

## 7. Risks and what this report did not verify

* The App Store position now rests on the terms in force in 2026 (DPLA FOSS
  clause and Exhibit B, Media Services Terms §F, Standard EULA; [S47], [S48],
  [S10]) read against GPLv2 section 6 and AGPLv3 section 10, plus the FSF's
  2010 analysis and the VLC/GNU Go history. Apple has not said publicly whether
  GPL apps are allowed, and no court has ruled. I did not re-read the current
  App Store Review Guidelines.
* Google Play: I read the DDA (effective 15 Sep 2025) but not the Developer
  Program Policies it incorporates, and I did not analyse Microsoft Store,
  F-Droid or Linux distribution policies. Android developer verification is
  rolling out (Brazil from 30 Sep 2026, global from January 2027) and may change
  the sideloading analysis in §4.2.
* The lineage scan is exact-line matching on the 5.4.21 archive tree. It
  cannot see renamed variables or reordered code. Re-running it with the 4.9.50
  `net/dccp` tree (`--linux-tree` pointing at a directory holding 4.9.50
  `net/dccp` and `dccp.h` plus the 5.4.21 `ipv4`, `sctp`, `tipc` controls) gives
  G1 84.9% raw / 84.3% DCCP-unique, G2 35.0% / 18.5%, G4 1.7% / 0.5%, G5 3.4% /
  0.5%, so the choice of kernel version is not a material limitation; other
  versions were not compared. Shared kernel idioms inflate the raw score, which
  is why the report shows a DCCP-unique share and noise-floor columns; treat G2
  as a range (18.6% to 35.5%), not as a lower bound.
* The GStreamer plugin comparison uses the `gst-plugins-bad` 1.4.0 `gst/dccp`
  files only; earlier upstream versions of those files were not compared.
* Blame data credits whoever committed an import; it does not prove authorship
  of code that was imported from elsewhere.
* Contributor-assignment agreements, UFAL policies and any employment or
  scholarship contracts were not available.
* Patents: no patent search was done. Apache-2.0's patent grant helps users but
  does not tell you whether any patent reads on GMTP.
* The FSF's FAQ answers are positions of the licence author, not court
  rulings.

## 8. Decisions needed from Leandro

| # | Decision | Recommended default |
| --- | --- | --- |
| D1 | Choose the licence strategy for new `core/`, `lib/` and ports | O3a (`GPL-2.0-only OR Apache-2.0`); O3b if you prefer BSD simplicity |
| D2 | Keep or revise the 2 Dec 2026 AGPL-3.0-only rule for user space, **including the AGPL wire codec in `app/web/src/gmtp-wire.mjs`**, which must be relicensed or rewritten from the spec to become `GPL-2.0-only OR Apache-2.0` under O3a | Revise: AGPL is incompatible with the kernel module, the App Store and Zephyr/NuttX (§4) |
| D3 | GStreamer plugin: the existing code descends from LGPL `gst-plugins-bad` code. Of the 207 surviving matching significant lines, 185 are yours and 22 are by Stefan Kost, Tim-Philipp Müller and Vincent Penquerc'h. It stays `LGPL-2.0-or-later` until you (a) obtain consent from those three, or (b) replace the ~22 lines, in either case confirming your 2008 rights. A full clean-room rewrite (c) is the fallback if (a) and (b) are not available. After (a), (b) or (c), use the dual licence, or `LGPL-2.1-or-later OR Apache-2.0` for upstream inclusion | (a) or (b) first; (c) only if needed. Until then set `GST_LICENSE "LGPL"` and keep the LGPL header. Outreach needs your approval; no contact made |
| D4 | Copyleft or permissive for relay and UCC (G4)? | Permissive with consent from the holders (Wendell and Mario); MPL-2.0 for G4 if reciprocity matters more |
| D5 | Authorise approaching Wendell Silva Soares, Mario Menezes and UFAL's NIT about relicensing consent (no contact made) | Yes, in your own words, naming recipients and text |
| D6 | Authorise a lawyer review and a cost forecast (no spend made) | Yes, before the first release |
| D7 | Housekeeping PR for SPDX tags, upstream notices, ns-3 and Ext JS licence wording and `GST_LICENSE` | Yes |

After D1-D4, the decision is recorded on #60 (acceptance criterion 2 of #92).

## 9. Sources (all checked 2 Dec 2026)

Status = HTTP status returned to the `curl`/WebFetch check from the box on
2 Dec 2026 (re-checked for revision 2). `gnu.org`, `github.com` blob pages and
`planalto.gov.br` rate-limit or block automated requests intermittently; a
403/429/503/000 on a re-check is not evidence that the page is missing. "Read" =
the passage cited was read from the page text; "search extract" = only the
extract returned by a search was read. S16 and S24 were upgraded from search
extracts to full reads in revision 2.

| ID | Source | Status |
| --- | --- | --- |
| S1 | FSF, "GPL Enforcement in Apple's App Store", 25 May 2010: <https://www.fsf.org/news/2010-05-app-store-compliance> | 200, read |
| S2 | FSF, "More about the App Store GPL Enforcement", 26 May 2010: <https://www.fsf.org/blogs/licensing/more-about-the-app-store-gpl-enforcement> | 200, read |
| S3 | Ars Technica, "FSF: Apple's iTunes Store terms of service at odds with GPL", 2010: <https://arstechnica.com/gadgets/2010/05/fsf-apples-itunes-store-terms-of-service-at-odds-with-gpl/> | 200, read via search extract |
| S4 | Ars Technica, "VLC for iOS vanishes 2 months after eruption of GPL dispute", 10 Jan 2011: <https://arstechnica.com/gadgets/2011/01/vlc-for-ios-vanishes-2-months-after-eruption-of-gpl-dispute/> | 200, read via search extract |
| S5 | Ars Technica, "VLC media player returns to the iOS App Store after 30-month hiatus", 18 Jul 2013: <https://arstechnica.com/gadgets/2013/07/vlc-media-player-returns-to-the-ios-app-store-after-30-month-hiatus/> | 200, read via search extract |
| S6 | Felix Paul Kühne, "VLC for iOS 2.0", 18 Jul 2013: <https://www.feepk.net/2013/07/18/vlc-for-ios-2/> | 200, read |
| S7 | VideoLAN press release "VLC for iOS 2.0": <https://vlc-player.github.io/press/ios2out.html> | 200, read |
| S8 | The Register, "Apple picks death not compliance for open source iPhone game", 27 May 2010: <https://www.theregister.com/software/2010/05/27/apple-picks-death-not-compliance-for-open-source-iphone-game/1021858> | 200, search extract only |
| S9 | Signal-iOS `README.md` and `LICENSE` (AGPL-3.0, App Store badge): <https://raw.githubusercontent.com/signalapp/Signal-iOS/main/README.md>, <https://raw.githubusercontent.com/signalapp/Signal-iOS/main/LICENSE> | 200, read |
| S10 | Apple, Licensed Application End User License Agreement: <https://www.apple.com/legal/internet-services/itunes/dev/stdeula/> | 200, read |
| S11 | GNU GPL version 2 (sections 2, 3, 6): <https://www.gnu.org/licenses/old-licenses/gpl-2.0.html> | 200, read (`gnu.org` returned 403 to WebFetch; `curl` with a browser user agent worked) |
| S12 | GNU AGPL version 3: <https://www.gnu.org/licenses/agpl-3.0.html> | 200 at first check; later re-checks from the box returned 403/000 (`gnu.org` rate-limits) |
| S13 | FSF, "Various Licenses and Comments about Them" (Apache-2.0, AGPLv3, LGPL-2.1, GPLv2 compatibility): <https://www.gnu.org/licenses/license-list.html> | 200, read |
| S14 | FSF, GPL FAQ (HeardOtherLicense, ReleaseUnderGPLAndNF, SystemLibraryException, GPLPlugins, Tivoization): <https://www.gnu.org/licenses/gpl-faq.html> | 200, read |
| S15 | Linux kernel, "Linux kernel licensing rules": <https://docs.kernel.org/process/license-rules.html> | 200, read |
| S16 | Zephyr Project Charter (14, IP policy), 17 Mar 2025: <https://zephyrproject.org/wp-content/uploads/2025/04/zephyr_charter_031725a.pdf> | 200, read (section 14(a)-(d) in full, via `pdftotext`) |
| S17 | Zephyr `doc/contribute/external.rst`: <https://raw.githubusercontent.com/zephyrproject-rtos/zephyr/main/doc/contribute/external.rst> | 200, read |
| S18 | Zephyr `doc/develop/modules.rst` (module licensing requirements): <https://raw.githubusercontent.com/zephyrproject-rtos/zephyr/main/doc/develop/modules.rst> | 200, read |
| S19 | Zephyr, "Licensing of Zephyr Project components": <https://docs.zephyrproject.org/latest/LICENSING.html> | 200, read |
| S20 | Apache NuttX, "Licensing": <https://nuttx.apache.org/docs/latest/introduction/licensing.html> | 200, read |
| S21 | FreeRTOS-Kernel `LICENSE.md` (MIT): <https://raw.githubusercontent.com/FreeRTOS/FreeRTOS-Kernel/main/LICENSE.md> | 200, read |
| S22 | lwIP `COPYING` (BSD-3-Clause): <https://raw.githubusercontent.com/lwip-tcpip/lwip/master/COPYING> (project page: <https://savannah.nongnu.org/projects/lwip/>) | 200, read |
| S23 | RIOT `LICENSE` (LGPL-2.1): <https://raw.githubusercontent.com/RIOT-OS/RIOT/master/LICENSE> | 200, read |
| S24 | FreeBSD Licensing Policy: <https://docs.freebsd.org/en/articles/license-guide/> | 200, read (policy text incl. "static GENERIC kernel" and Apache/LLVM sentences) |
| S25 | The FreeBSD Copyright (BSD-2-Clause text): <https://www.freebsd.org/copyright/freebsd-license/> | 200, read |
| S26 | Android Open Source Project, "Licenses": <https://source.android.com/docs/setup/about/licenses> | 200, read |
| S27 | Apache Software Foundation, "Third-Party License Policy" (Category X lists GNU GPL 1, 2, 3): <https://www.apache.org/legal/resolved.html> | 200, read |
| S28 | Apache License 2.0: <https://www.apache.org/licenses/LICENSE-2.0> | 200 |
| S29 | Microsoft, "Driver signing policy": <https://learn.microsoft.com/en-us/windows-hardware/drivers/install/kernel-mode-code-signing-policy--windows-vista-and-later-> | 200, read |
| S30 | Microsoft, "Attestation sign Windows drivers": <https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/code-signing-attestation> | 200, read |
| S31 | Microsoft, "Manage code signing certificates": <https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/get-a-code-signing-certificate> | 200, read |
| S32 | OpenVPN `tap-windows6` `COPYING`: <https://raw.githubusercontent.com/OpenVPN/tap-windows6/master/COPYING> | 200, read |
| S33 | WinFsp `License.txt`: <https://raw.githubusercontent.com/winfsp/winfsp/master/License.txt> | 200, read |
| S34 | GStreamer, "Licensing your applications and plugins for use with GStreamer": <https://gstreamer.freedesktop.org/documentation/frequently-asked-questions/licensing.html> | 200, read |
| S35 | GStreamer `gst/gstplugin.c` (`known_licenses`, incl. "MPL-2.0" and "Apache 2.0 ... Since: 1.22"): <https://gitlab.freedesktop.org/gstreamer/gstreamer/-/raw/main/subprojects/gstreamer/gst/gstplugin.c> | 200, read |
| S36 | Older GStreamer `gstplugin.c` (refuses plugins with an invalid licence), mirror: <https://raw.githubusercontent.com/Xilinx/gstreamer/master/gst/gstplugin.c> | 200, read |
| S37 | ns-3 project, "About" (GNU GPLv2): <https://www.nsnam.org/about/> | 200, read |
| S38 | SPDX 2.3.1 Annex D, licence expressions (`OR`, `AND`, `WITH`): <https://spdx.github.io/spdx-spec/v2.3.1/SPDX-license-expressions/> | 200, read |
| S39 | Mozilla, MPL 2.0 FAQ (Larger Work, Secondary Licenses): <https://www.mozilla.org/en-US/MPL/2.0/FAQ/> | 200, read |
| S40 | Developer Certificate of Origin: <https://developercertificate.org/> | 200 |
| S41 | REUSE specification: <https://reuse.software/spec-3.3/> | 200 |
| S42 | Lei 9.609/1998 (Brazil, software law), arts. 2 §1, 4, 4 §2, 4 §3, 6 III: <https://www.planalto.gov.br/ccivil_03/leis/l9609.htm> | Read via WebFetch on 2 Dec 2026 (revision 2); `curl` from the box fails (TLS/connection error), so treat as "blocked for curl, readable" |
| S43 | US Copyright Office, "Copyright and Artificial Intelligence, Part 2: Copyrightability" (Jan 2025): <https://copyright.gov/ai/Copyright-and-Artificial-Intelligence-Part-2-Copyrightability-Report.pdf> | 200, read ("prompts alone, however, at this stage ...") |
| S44 | RFC 5348, TCP Friendly Rate Control (TFRC): <https://www.rfc-editor.org/rfc/rfc5348> | 200 |
| S45 | IETF Trust Legal Provisions (code components, Revised BSD): <https://trustee.ietf.org/documents/trust-legal-provisions/tlp-5/> | 200, read |
| S46 | Linux commit `2a63dd0edf38`, "net: Retire DCCP socket." (from the OS study, `cro/reports/os-support-study.md` in `leandromsales/bot-gmtp`): <https://github.com/torvalds/linux/commit/2a63dd0edf388802074f1d4d6b588a3b4c380688> | 200 |
| S47 | Apple Developer Program License Agreement (English PDF; "FOSS" definition, section 3.3.4(A)(v), section 3.2(e), Schedule 1 sections 3.2 and Exhibit B): <https://developer.apple.com/support/downloads/terms/apple-developer-program/Apple-Developer-Program-License-Agreement-English.pdf> | 200, read (downloaded and converted with `pdftotext`; no login needed) |
| S48 | Apple Media Services Terms and Conditions, section F "Services and Content Usage Rules" (last updated 14 Sep 2026): <https://www.apple.com/legal/internet-services/itunes/us/terms.html> | 200, read |
| S49 | Google Play Developer Distribution Agreement (effective 15 Sep 2025; sections 4.1, 4.4, 5.1-5.3, 8.3): <https://play.google/developer-distribution-agreement.html> | 200, read (no login needed) |
| S50 | Android Developers, "Sign your app" (Play App Signing): <https://developer.android.com/studio/publish/app-signing> | 200, read via search extract |
| S51 | Android Developers, "Android developer verification" guide: <https://developer.android.com/developer-verification/guides> | 200, read via search extract |
| S52 | Android Developers Blog, "Expanding Android developer verification in 2027", 19 Nov 2026: <https://developer.android.com/blog/posts/android-developer-verification-2027> | 200, read |
| S53 | Lei 10.973/2004 (Brazil, Innovation Law; arts. 11 and 16 on assignment of rights and the NIT): <https://www.planalto.gov.br/ccivil_03/_ato2004-2006/2004/lei/l10.973.htm> | Read via WebFetch; `curl` from the box fails (TLS/connection error) |
| S54 | Upstream GStreamer DCCP plugin: `gst-plugins-bad` 1.4.0 `gst/dccp` (<https://raw.githubusercontent.com/GStreamer/gst-plugins-bad/1.4.0/gst/dccp/gstdccp.c>, history <https://github.com/GStreamer/gst-plugins-bad/commits/1.4.0/gst/dccp>; also <https://gitlab.freedesktop.org/gstreamer/gst-plugins-bad/-/tree/1.4.0/gst/dccp>) | 200, read (files compared by the scan; author counts from a clone, `git log 1.4.0 --format=%an -- gst/dccp`) |
| S55 | Mozilla Public License 2.0 (section 2.1(b) patent licence): <https://www.mozilla.org/en-US/MPL/2.0/> | 200, read |
| S56 | Android Developer Console Help, "Understanding Android developer verification" (ADB still works; an advanced flow is mentioned, without the 24-hour/restart steps): <https://support.google.com/android-developer-console/answer/16561738> | 200, read via search extract |
| S57 | Android Help, "Allow app installs from unverified developers" (advanced flow: developer options, 24-hour security delay, then seven days or indefinitely): <https://support.google.com/android/answer/17588095> | 200, read |
| S58 | Android Developers Blog, "Android developer verification: Balancing openness and choice with safety", 19 Mar 2026 (enable developer mode, confirm, restart and reauthenticate, one-day wait, seven days or indefinitely): <https://developer.android.com/blog/posts/android-developer-verification-balancing-openness-and-choice-with-safety> | 200, read |

Repository evidence: `LICENSE`, `COPYING.GPL-2.0`, `COPYING.AGPL-3.0`,
commit `a8fbd2059`, `gmtp/` headers, `app/web/` and `docs/web-browser-gmtp.md`,
`app/gstreamer/gst-plugin-gmtp/src/`, `app/openwrt/luci/extjs4/license.txt`,
`linux/host/old/linux-5.4.21/net/{dccp,gmtp}`, and `git shortlog`/`git blame` on
`origin/main` at `82398e5f9`. Upstream GStreamer DCCP plugin: see S54.

## Appendix A. Lineage scan, per file

Output of `docs/decisions/licensing-lineage-scan.py`, reproduced verbatim, run
from the repository root on `origin/main` `82398e5f9` with

```
python3 docs/decisions/licensing-lineage-scan.py --root . --markdown \
    --include-ns3 --patch-headers \
    --gst-upstream DIR --gst-rev b4f9ea266 \
    --gst-blame-repo CLONE --gst-blame-rev 1.4.0
```

where `DIR` holds the five upstream `gst/dccp/gstdccp*.c` files from
`gst-plugins-bad` tag 1.4.0 ([S54]) and `CLONE` is a checkout of
https://github.com/GStreamer/gst-plugins-bad (or the GitLab mirror) that
contains that tag. Equivalent blame dumps can be saved and read instead:

```
for f in gstdccp.c gstdccpclientsrc.c gstdccpclientsink.c \
         gstdccpserversrc.c gstdccpserversink.c; do
  git -C CLONE blame --line-porcelain 1.4.0 -- gst/dccp/$f > DIR/$f.blame
done
python3 docs/decisions/licensing-lineage-scan.py --root . --markdown \
    --gst-upstream DIR --gst-rev b4f9ea266 --gst-blame-dir DIR
```

`--gst-rev` and the blame options require `--gst-upstream`. Columns and rounding
are defined in §2. `host/net/gmtp` symlinks most files to `common/net/gmtp`; only
`gmtp.h`, `ipv4.c` and `proto.c` are separate regular files, and the script finds
them with `os.path.islink`. The stderr warning of this run was:
`warning: no significant lines (listed with n/a, excluded from percentages): common/net/gmtp/hash.h`.
The "GStreamer plugin vs upstream" revision `b4f9ea266` is Wendell's first
plugin commit (2 Jul 2015); `HEAD` is the working tree. The blame tables
attribute a significant line that occurs more than once upstream to the
**majority** author (ties broken by the first occurrence in file order); one
HEAD line in `gstgmtp.c` (`GST_ELEMENT_ERROR (... OPEN_READ ...)`) occurs four
times upstream (3 Leandro, 1 Руслан Ижбулатов) and is therefore attributed to
Leandro. This is exact-line attribution, not proof of copyright.

Scanned 38 regular C source/header files (gmtp/common + gmtp/host; symlinks and gmtp/ns3 excluded).

| File | LoC | Sig. lines | DCCP raw | DCCP-unique | sctp floor | tipc floor | SPDX tag |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `common/net/gmtp/gmtp-inter/build.c` | 675 | 410 | 2.9% | 0.2% | 1.2% | 2.0% | none |
| `common/net/gmtp/gmtp-inter/gmtp-inter.c` | 492 | 249 | 4.4% | 4.0% | 0.8% | 0.4% | none |
| `common/net/gmtp/gmtp-inter/gmtp-inter.h` | 214 | 114 | 0.0% | 0.0% | 0.0% | 0.0% | none |
| `common/net/gmtp/gmtp-inter/hash-inter.c` | 261 | 135 | 0.7% | 0.0% | 0.7% | 0.7% | none |
| `common/net/gmtp/gmtp-inter/hash-inter.h` | 201 | 87 | 0.0% | 0.0% | 1.1% | 2.3% | none |
| `common/net/gmtp/gmtp-inter/input-inter.c` | 821 | 464 | 0.2% | 0.0% | 0.0% | 0.0% | none |
| `common/net/gmtp/gmtp-inter/mcc-inter.c` | 116 | 42 | 0.0% | 0.0% | 0.0% | 0.0% | none |
| `common/net/gmtp/gmtp-inter/mcc-inter.h` | 40 | 12 | 0.0% | 0.0% | 0.0% | 0.0% | none |
| `common/net/gmtp/gmtp-inter/output-inter.c` | 417 | 218 | 1.8% | 0.0% | 0.0% | 0.0% | none |
| `common/net/gmtp/gmtp-inter/relay.c` | 120 | 58 | 0.0% | 0.0% | 0.0% | 0.0% | none |
| `common/net/gmtp/gmtp-inter/ucc.c` | 356 | 183 | 2.2% | 0.0% | 2.2% | 1.6% | none |
| `common/net/gmtp/gmtp-inter/ucc.h` | 59 | 31 | 3.2% | 0.0% | 6.5% | 3.2% | none |
| `common/net/gmtp/gmtp_compat.h` | 177 | 65 | 29.2% | 3.1% | 9.2% | 6.2% | GPL-2.0 |
| `common/net/gmtp/gmtp_hashtables.c` | 282 | 114 | 7.0% | 0.0% | 7.0% | 3.5% | none |
| `common/net/gmtp/gmtp_hashtables.h` | 51 | 19 | 5.3% | 0.0% | 5.3% | 10.5% | none |
| `common/net/gmtp/hash.h` | 14 | 0 | n/a | n/a | n/a | n/a | GPL-2.0-only |
| `common/net/gmtp/hash/client.c` | 152 | 68 | 0.0% | 0.0% | 0.0% | 0.0% | none |
| `common/net/gmtp/hash/hash.c` | 158 | 72 | 5.6% | 0.0% | 2.8% | 5.6% | none |
| `common/net/gmtp/hash/hash.h` | 218 | 87 | 2.3% | 0.0% | 2.3% | 3.4% | GPL-2.0-only |
| `common/net/gmtp/hash/hash_client.c` | 201 | 85 | 1.2% | 1.2% | 0.0% | 2.4% | none |
| `common/net/gmtp/hash/hash_server.c` | 284 | 152 | 3.9% | 1.3% | 2.0% | 2.6% | none |
| `common/net/gmtp/input.c` | 951 | 434 | 28.1% | 16.4% | 5.1% | 3.9% | GPL-2.0-or-later |
| `common/net/gmtp/mcc.h` | 22 | 5 | 40.0% | 40.0% | 0.0% | 0.0% | GPL-2.0-or-later |
| `common/net/gmtp/mcc/loss_interval.c` | 194 | 75 | 82.7% | 82.7% | 0.0% | 0.0% | none |
| `common/net/gmtp/mcc/loss_interval.h` | 60 | 16 | 75.0% | 75.0% | 0.0% | 0.0% | none |
| `common/net/gmtp/mcc/mcc_equation.c` | 713 | 587 | 98.8% | 98.8% | 0.0% | 0.0% | none |
| `common/net/gmtp/mcc/mcc_input.c` | 298 | 132 | 40.9% | 40.2% | 0.0% | 0.0% | none |
| `common/net/gmtp/mcc/mcc_proto.c` | 38 | 9 | 77.8% | 77.8% | 0.0% | 0.0% | none |
| `common/net/gmtp/mcc/mcc_proto.h` | 59 | 20 | 80.0% | 75.0% | 0.0% | 0.0% | none |
| `common/net/gmtp/mcc/packet_history.c` | 362 | 142 | 70.4% | 67.6% | 0.7% | 0.7% | none |
| `common/net/gmtp/mcc/packet_history.h` | 115 | 27 | 81.5% | 81.5% | 0.0% | 0.0% | none |
| `common/net/gmtp/minisocks.c` | 240 | 95 | 44.2% | 28.4% | 2.1% | 1.1% | GPL-2.0-or-later |
| `common/net/gmtp/output.c` | 909 | 459 | 32.7% | 17.4% | 5.9% | 5.9% | GPL-2.0-or-later |
| `common/net/gmtp/sockopt.c` | 228 | 121 | 36.4% | 13.2% | 19.0% | 15.7% | GPL-2.0-or-later |
| `common/net/gmtp/timer.c` | 354 | 161 | 42.9% | 22.4% | 8.1% | 8.1% | GPL-2.0-or-later |
| `host/net/gmtp/gmtp.h` | 333 | 173 | 25.4% | 23.7% | 0.0% | 0.6% | GPL-2.0-only |
| `host/net/gmtp/ipv4.c` | 1507 | 730 | 42.5% | 17.1% | 11.2% | 2.9% | GPL-2.0-or-later |
| `host/net/gmtp/proto.c` | 1473 | 733 | 34.9% | 21.0% | 8.5% | 5.9% | GPL-2.0-or-later |

| Group | Files | LoC | Sig. lines | DCCP raw | DCCP-unique | sctp floor | tipc floor |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| G1 mcc/ (TFRC/CCID3 lineage) | 9 | 1861 | 1013 | 84.4% | 83.8% | 0.1% | 0.1% |
| G2 socket core | 9 | 6172 | 2971 | 35.5% | 18.6% | 8.0% | 4.9% |
| G4 gmtp-inter/ (relay, UCC) | 12 | 3772 | 2003 | 1.7% | 0.5% | 0.7% | 0.8% |
| G5 hash tables | 8 | 1360 | 597 | 3.7% | 0.5% | 2.7% | 3.2% |
| **Total** | 38 | 13165 | 6584 | 29.9% | 21.5% | 4.1% | 2.8% |

SPDX tally: GPL-2.0: 1, GPL-2.0-only: 3, GPL-2.0-or-later: 8, none: 26

ns3 copies (regular files only, excluded from totals):
| File | LoC | Sig. lines | DCCP raw | DCCP-unique | sctp floor | tipc floor | SPDX tag |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `ns3/net/gmtp/gmtp.h` | 334 | 174 | 27.6% | 25.3% | 0.0% | 0.6% | GPL-2.0-only |
| `ns3/net/gmtp/ipv4.c` | 1499 | 731 | 43.6% | 18.1% | 11.5% | 2.9% | GPL-2.0-or-later |
| `ns3/net/gmtp/proto.c` | 1471 | 738 | 35.6% | 21.1% | 8.5% | 5.8% | GPL-2.0-or-later |

Registration headers under linux/patches (kernel-side, outside gmtp/):
| File | LoC | Sig. lines | DCCP raw | DCCP-unique | sctp floor | tipc floor | SPDX tag |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `linux/patches/host-linux-net-next-latest/include/linux/gmtp.h` | 411 | 184 | 37.0% | 32.1% | 4.3% | 1.6% | none |
| `linux/patches/host-linux-net-next-latest/include/net/netns/gmtp.h` | 11 | 3 | 0.0% | 0.0% | 0.0% | 0.0% | none |
| `linux/patches/host-linux-net-next-latest/include/uapi/linux/gmtp.h` | 375 | 143 | 18.2% | 18.2% | 0.0% | 0.0% | none |
| `linux/patches/ns3-linux-net-next-nuse-latest/include/linux/gmtp.h` | 411 | 184 | 37.0% | 32.1% | 4.3% | 1.6% | none |
| `linux/patches/ns3-linux-net-next-nuse-latest/include/net/netns/gmtp.h` | 11 | 3 | 0.0% | 0.0% | 0.0% | 0.0% | none |
| `linux/patches/ns3-linux-net-next-nuse-latest/include/uapi/linux/gmtp.h` | 375 | 143 | 18.2% | 18.2% | 0.0% | 0.0% | none |

GStreamer plugin vs upstream gst-plugins-bad gst/dccp (lines matching after dccp->gmtp rename):
| File | Revision | Sig. lines | Matching | Share |
| --- | ---: | ---: | ---: | ---: |
| `gstgmtp.c` | b4f9ea266 | 204 | 204 | 100.0% |
| `gstgmtp.c` | HEAD | 176 | 9 | 5.1% |
| `gstgmtpclientsrc.c` | b4f9ea266 | 171 | 171 | 100.0% |
| `gstgmtpclientsrc.c` | HEAD | 180 | 51 | 28.3% |
| `gstgmtpclientsink.c` | b4f9ea266 | 135 | 135 | 100.0% |
| `gstgmtpclientsink.c` | HEAD | 154 | 49 | 31.8% |
| `gstgmtpserversrc.c` | b4f9ea266 | 162 | 162 | 100.0% |
| `gstgmtpserversrc.c` | HEAD | 163 | 44 | 27.0% |
| `gstgmtpserversink.c` | b4f9ea266 | 194 | 194 | 100.0% |
| `gstgmtpserversink.c` | HEAD | 214 | 54 | 25.2% |

Upstream gst/dccp authorship at 1.4.0 (`git blame --line-porcelain`, all lines):
| File | Lines | Leandro | Others | Other authors |
| --- | ---: | ---: | ---: | ---: |
| `gstdccp.c` | 560 | 457 | 103 | Руслан Ижбулатов 73, Jan Schmidt 10, Mark Nauwelaerts 7, Benjamin Otte 4, Edward Hervey 4, Sebastian Dröge 2, Tim-Philipp Müller 2, Rob Clark 1 |
| `gstdccpclientsrc.c` | 406 | 389 | 17 | Stefan Kost 7, Jan Schmidt 4, Benjamin Otte 3, Tim-Philipp Müller 3 |
| `gstdccpclientsink.c` | 336 | 313 | 23 | Vincent Penquerc'h 12, Stefan Kost 5, Benjamin Otte 3, Tim-Philipp Müller 3 |
| `gstdccpserversrc.c` | 391 | 378 | 13 | Stefan Kost 7, Benjamin Otte 3, Tim-Philipp Müller 3 |
| `gstdccpserversink.c` | 466 | 430 | 36 | Tim-Philipp Müller 21, Stefan Kost 7, Edward Hervey 5, Benjamin Otte 3 |

Total: 2159 lines, Leandro Melo de Sales 1967, others 192.

Authorship of significant lines that still match at HEAD (majority author if a line occurs more than once upstream):
| File | Matching sig. lines | Authors |
| --- | ---: | ---: |
| `gstgmtp.c` | 9 | Leandro Melo de Sales 9 |
| `gstgmtpclientsrc.c` | 51 | Leandro Melo de Sales 46, Stefan Kost 4, Tim-Philipp Müller 1 |
| `gstgmtpclientsink.c` | 49 | Leandro Melo de Sales 43, Stefan Kost 4, Tim-Philipp Müller 1, Vincent Penquerc'h 1 |
| `gstgmtpserversrc.c` | 44 | Leandro Melo de Sales 40, Stefan Kost 3, Tim-Philipp Müller 1 |
| `gstgmtpserversink.c` | 54 | Leandro Melo de Sales 47, Stefan Kost 6, Tim-Philipp Müller 1 |

Total: 207 matching significant lines; Leandro Melo de Sales 185 (89.4%), Stefan Kost 17 (8.2%), Tim-Philipp Müller 4 (1.9%), Vincent Penquerc'h 1 (0.5%); third-party lines 22.

