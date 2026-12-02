# GMTP licensing analysis for the multi-OS program (issue #92)

| Field | Value |
| --- | --- |
| Issue | [#92](https://github.com/leandromsales/gmtp/issues/92) (epic [#58](https://github.com/leandromsales/gmtp/issues/58), ADR [#60](https://github.com/leandromsales/gmtp/issues/60)) |
| Status | **Draft for Leandro's decision.** Nothing in this report changes any licence. |
| Author | GMTP-CRO |
| Date | 2 Dec 2026 (America/Maceio) |
| Repository state analysed | `origin/main` at `1b37d38fa` (merge of PR #57) |
| Decision needed | Licence for `core/`, `hal/`, `transport/udp/`, `lib/libgmtp/`, `relayd/`, `gst/`, `os/*` (see §6) |

> **Disclaimer.** This is a technical and licensing analysis prepared by an
> engineering/research agent. It is **not legal advice** and no conclusion here
> is final until a lawyer who knows Brazilian and US copyright law has reviewed
> it (issue #92, scope item 2). Statements about what the FSF, Apple, Microsoft,
> Google, the Zephyr project and others say are quoted or paraphrased from the
> sources in §9, each checked on 2 Dec 2026. FSF positions are advocacy
> positions and no court has ruled on the App Store question.

## 1. Summary for Leandro

1. **You cannot relicense the existing kernel code alone.** All 38 C files that
   make up the current protocol (`gmtp/`, 13,165 lines) either descend from the
   Linux DCCP stack or were written by other people (mostly Wendell Silva Soares). A line-level scan finds 84% of the MCC
   (TFRC) files and 35% of the socket-core files identical to Linux
   `net/dccp` (the relay and hash tables score 1-3%). The MCC files carry the
   Waikato, Aberdeen, Conectiva and Lulea copyrights and say "GPL v2 or later".
   Most of the rest is authored by Wendell Silva Soares (git history), with
   Mario Menezes on the hash tables and UFAL named in headers. See §3.
2. **The decision of 2 Dec 2026 (commit `a8fbd2059`: kernel GPL-2.0-only,
   everything user-space AGPL-3.0-only) conflicts with the multi-OS goals.**
   AGPL-3.0 is not compatible with GPL-2.0-only (so AGPL code cannot share a
   binary with the kernel module, which defeats the shared-core goal); the FSF
   says its App Store analysis applies to the AGPL too; Zephyr and NuttX
   (Apache-2.0) can only be combined with it by turning the whole firmware into
   AGPL-3.0; and it removed the LGPL header that the GStreamer plugin was born
   with. See §4.
3. **Recommended option: O3a, tiered licensing.** Keep the existing kernel code
   and the new Linux kernel adapter under GPL-2.0 (nothing else is legally
   possible for them). Write the **new** portable code (`core/`, `hal/`,
   `transport/udp/`, `lib/libgmtp/`, `relayd/`, OS back-ends, embedded ports)
   from the protocol spec (#62) as original work, as
   `GPL-2.0-only OR Apache-2.0`, with a documented provenance gate. The GStreamer
   plugin follows the same rule (or `LGPL-2.1-or-later OR Apache-2.0` if you want
   upstream GStreamer inclusion). Apache-2.0 matches Zephyr, NuttX and Android
   and is accepted by GStreamer and the kernel (as a dual licence); BSD-2-Clause
   is a valid alternative (O3b).
4. **Nothing needs to be decided to start unblocked work.** Docs, specs, CI,
   HAL header design and Linux-only work can proceed. Per #60, no file may be
   added under `core/` before the decision.
5. **What I need from you** is listed in §8 (seven decisions; no messages have
   been sent to anyone and nothing was spent).

## 2. Method and scope

* Cloned `leandromsales/gmtp` into an isolated directory and read `LICENSE`,
  `COPYING.*`, SPDX tags, copyright headers, `MODULE_LICENSE()` lines and git
  history (586 commits, 2013-2026).
* Measured Linux lineage with `docs/decisions/licensing-lineage-scan.py`
  (added next to this report; run from the repository root). It normalises
  lines (`dccp`->`gmtp`, `ccid3`/`tfrc`->`mcc`) and counts significant lines that
  also exist in the archived Linux 5.4.21 `net/dccp` tree. A control column
  counts lines found only in Linux TCP sources. The result is a screening
  heuristic: it shows where relicensing is risky, it does not prove copying or
  independent creation.
* Researched licence interplay for each platform in the issue (§4) and
  verified every URL (§9).

Out of scope: formal legal opinion, patents, export control (Signal's README
mentions US EAR; not analysed here), trademark policy for the name "GMTP"
(recommended as a follow-up in §7).

## 3. What the repository contains today

### 3.1 Declared licences

`LICENSE` (added 2 Dec 2026 by `a8fbd2059`, "decided by Leandro" per the commit
message) splits by path:

* `gmtp/` (Linux kernel code) and `app/kernel_modules/`: **GPL-2.0-only**.
* Everything else that runs in user space (GStreamer plugin and demo,
  `app/python`, `app/tests`, `app/include`, `app/ns-3-dce`, `app/vm-wendell`):
  **AGPL-3.0-only**.
* Third-party trees keep their own licences; a file with an SPDX header is
  licensed as the header says.

Observed inconsistencies (not fixed by this PR, see §7):

1. Epic #58 and #60 say the default is "GPL-2.0-only, as the code is today";
   `LICENSE` actually says AGPL-3.0-only for user space.
2. `LICENSE` says "GPL-2.0-only" for all of `gmtp/`, but of the 38 files only
   4 carry `GPL-2.0-only`/`GPL-2.0`, 8 carry `GPL-2.0-or-later` and **26 carry no
   SPDX tag**. The MCC files say in their text "GPL version 2 or (at your option)
   any later version". `MODULE_LICENSE("GPL")` appears in 4 files (it does not
   distinguish only/or-later, see [S15]).
3. The six registration headers in `linux/patches/*/include/**/gmtp.h`
   (including the wire-format header `include/uapi/linux/gmtp.h`) have no SPDX
   tag and no `Linux-syscall-note`.
4. `app/include/gmtp.h` (user-space ABI constants copied from the kernel uapi)
   is `GPL-2.0-or-later`, and `app/tests/gmtp_socket_smoke.c` is
   `GPL-2.0-or-later`, while `LICENSE` calls `app/include` AGPL-3.0-only. A
   permissive `libgmtp` must **not** include a GPL header; wire constants must
   be redefined from the spec (#62).
5. `app/ns-3-dce/` is declared AGPL-3.0-only, but ns-3 is GPLv2 ([S37]) and
   AGPL-3.0 is not compatible with GPLv2 ([S13]); the scenario programs link
   ns-3/DCE. This needs a per-file review (most `*.cc` files have no header).
6. The GStreamer plugin sets `GST_LICENSE "AGPL"`, which is not one of the
   licence strings GStreamer knows ([S35]). Current GStreamer `main` only logs a
   warning; older GStreamer snapshots refuse to load such a plugin ([S36]).

### 3.2 Who wrote what (git evidence)

| Contributor (git author) | Evidence |
| --- | --- |
| Wendell Silva Soares (also "Wendell S. Soares", `wss@ic.ufal.br`) | Author of the commits that introduce and evolve the protocol sources in the archived trees (`linux/host/old/linux-4.9.50/net/gmtp`, `linux-5.4.21/net/gmtp`): every blamed line there. File headers read "Wendell Silva Soares <wendell@ic.ufal.br>", "Author: wendell" (`gmtp-inter/*`). 400+ commits under several name variants, 2014-2020. His 2016 dissertation is the source of `app/`. Blame on the archive trees credits whoever committed the import, so for the MCC files this says nothing about the original Linux authors. |
| Mario Menezes (`mariomenezes@...`) | Commits to `net/gmtp` in the 2015 trees (linux-4.0.3, linux-3.17.1 `gmtp-intra`); `hash/hash.c` says "Author: mario". |
| Joilnen Leite | 2016 commits import a `linux-next` tree; no GMTP code found. |
| Leandro Melo de Sales | Copyright "2007-2026" in the GStreamer plugin and demos; 2007 copyright in the original plugin header; 1,227 blamed lines in `app/gstreamer`, `app/include`, `app/tests`. |
| "PhD Thesis (Grok Bot)" | 2026 commits that moved sources into `gmtp/` (so blame on `gmtp/` credits the bot, not the authors). |
| Third parties named in headers | University of Waikato (Ian McDonald), University of Aberdeen, Arnaldo Carvalho de Melo / Conectiva, Gerrit Renker (comment in `mcc_input.c`), Nils-Erik Mattsson, Joacim Haggmark, Magnus Erixzon (Lulea). |
| Institution | "Adapted to GMTP by Copyright (c) 2015 Federal University of Alagoas, Maceio, Brazil" in the MCC files. |

Why this matters: copyright in each file belongs to its authors or to their
employer/sponsor. Brazilian software law gives the rights to the employer or
contracting body for programs developed under a contract or role that covers
research and development, and applies the same rule to scholarship holders and
interns ([S42], art. 4 and art. 4 §3). Whether UFAL holds rights over Wendell's
or your own earlier work is a question for UFAL's technology-transfer office
(NIT) and a lawyer; it cannot be answered from git.

### 3.3 Linux/DCCP lineage by component

Output of the scan (full table in Appendix A). "DCCP-like" = share of
significant lines that also appear in Linux 5.4.21 `net/dccp`; the TCP-only
control is 0-4% for every file, so generic kernel idioms do not explain the
numbers.

| Component | Files | LoC | DCCP-like | Copyright situation | Relicensable by Leandro alone? |
| --- | ---: | ---: | ---: | --- | --- |
| G1 `mcc/` (GMTP-MCC = TFRC/CCID3) | 9 | 1,861 | **84%** | Waikato, Aberdeen, Conectiva, Lulea, Linux authors + UFAL adaptation; "GPL v2 or later" | **No.** Must be replaced by a clean-room implementation from RFC 5348, or stay GPL. `mcc_equation.c` is 98% identical. |
| G2 socket core (`input.c`, `output.c`, `timer.c`, `minisocks.c`, `sockopt.c`, `host/ipv4.c`, `host/proto.c`, `gmtp.h`, `gmtp_compat.h`) | 9 | 6,172 | **35%** (24-44% per file) | Structure and idioms follow `net/dccp` (and TCP helpers); Linux contributors hold copyright in the shared parts; GMTP-specific logic by Wendell | **No.** Treat as a derivative of Linux DCCP. |
| G4 `gmtp-inter/` (relay, UCC) | 12 | 3,772 | 1% | Written for GMTP by Wendell; uses Linux kernel APIs throughout | Not alone: needs written consent from Wendell (and UFAL if it holds rights). No third-party text found. |
| G5 hash tables (`hash/`, `gmtp_hashtables.*`) | 8 | 1,360 | 3% | Wendell and Mario Menezes | Not alone: consent from both. |

The wire-format header (`include/uapi/linux/gmtp.h`, 375 lines) scores 17% and
`include/linux/gmtp.h` 36%; both are untagged.

Consequence for the shared core (#61, "extract the portable core from
`gmtp/common`"): extraction of G1 and G2 **inherits GPL and the third-party
copyrights**, whatever the target licence says. Extraction of G4 and G5 inherits
the authors' rights and needs their consent. The protocol itself (wire layout,
state machine, MCC/UCC behaviour as described in the thesis, papers and the spec
being written in #62) is not protected by copyright; Brazilian law also says
that similarity forced by functional characteristics, technical rules or a
limited number of ways to express an idea is not an infringement ([S42], art. 6
III). So a **new** implementation written from the spec can carry any licence
you choose, if it is genuinely independent of the Linux-derived expression.

## 4. How the licences interact with each target

### 4.1 Apple (macOS, iOS, iPadOS, tvOS)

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
* Apple's current Standard EULA says the app is licensed "as permitted by the
  Usage Rules" and keeps a carve-out for terms of open-source components ([S10]).
  Apple's terms have been amended since 2010 and I did not re-verify the current
  Usage Rules text against GPLv2 section 6. The practical risk (a complaint
  from any copyright holder leads to removal) has not been publicly resolved.

**Result.** GPL-2.0-only, AGPL-3.0 and, with caveats, LGPL are risky or
unavailable for an App Store library that third parties embed. MPL-2.0,
Apache-2.0, BSD and MIT are the options with a public precedent or no conflict.

### 4.2 Android and Google Play

* AOSP's own policy: Apache-2.0 is preferred; for user-space software Google
  prefers Apache, BSD or MIT "over other licenses such as the GNU Lesser General
  Public License", because device makers ship static system images and the LGPL
  requires re-linking, modification and reverse engineering rights ([S26]).
  The Linux kernel remains GPLv2 ([S26]).
* Kernel work for #87 (GKI/vendor modules): a module that uses
  `EXPORT_SYMBOL_GPL` symbols must declare a GPL-compatible `MODULE_LICENSE`;
  "Proprietary" modules taint the kernel and are refused those symbols ([S15]).
  A GMTP vendor module therefore has to be GPL-2.0-compatible, which the
  recommended dual licence is.
* I found no public enforcement precedent comparable to the App Store case for
  Google Play, and did not analyse the Play developer agreements. Treat that as
  an open point for the lawyer.

### 4.3 Embedded and RTOS stacks

| Stack | Licence | What it means for GMTP |
| --- | --- | --- |
| Zephyr | Apache-2.0 ([S16], [S19]) | New inbound contributions must be Apache-2.0 with DCO; other licences need a two-thirds Governing Board vote ([S16]). Code from other licences needs Governing Board approval ([S17]). A module in the default `west.yml` needs a permissive OSI-compliant main licence ([S18]). GMTP can only be an **out-of-tree module** unless it is Apache-2.0 (as one option of a dual licence). |
| Apache NuttX | Apache-2.0 ([S20]) | Same as Zephyr; the project is an Apache Software Foundation project, whose policy lists "GNU GPL 1, 2, 3" in Category X (not allowed in ASF products) ([S27]). |
| FreeRTOS kernel | MIT ([S21]) | GPL code can be linked, but the whole firmware image then falls under the GPL. |
| lwIP | BSD-3-Clause ([S22]) | Same as FreeRTOS. |
| RIOT | LGPL-2.1 ([S23]) | LGPL-2.1 is compatible with GPLv2 ([S13]); per-file checks needed for AGPL-3.0-only code. |
| FreeBSD | BSD-2-Clause preferred ([S24], [S25]) | GPL, APSL, CDDL code "must not be compiled into the static GENERIC kernel" but may be a pre-compiled module ([S24]). A GPL `gmtp.ko` out of tree is fine; in-tree needs BSD-2-Clause (preferred) or core@ approval. |

Two facts decide the embedded case:

1. The FSF says Apache-2.0 "is not compatible with GPL version 2" (patent
   termination and indemnification terms) but is compatible with GPLv3 ([S13]).
   A firmware image that links Zephyr or NuttX (Apache-2.0) and GMTP code under
   **GPL-2.0-only** cannot satisfy both licences. With **AGPL-3.0-only** it can,
   but the whole firmware must then be offered under AGPL-3.0, whose GPLv3
   lineage also brings the "User Product" installation-information duty (see the
   FSF's Tivoization entry, [S14]). Firmware vendors normally refuse that.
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
  ([S11], [S14]). A GPL-only GMTP driver is therefore workable, but the WDK
  statement needs lawyer sign-off; under the recommended dual licence the driver
  can use the Apache-2.0 option and avoid the question.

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
* GStreamer lists "Apache 2.0" as a known plugin licence since 1.22 ([S35]);
  "AGPL" is not in the list (see §3.1 item 6).
* History: the first plugin sources (July 2015, commit `b4f9ea266`) carry the
  2007 header "Copyright (C) 2007 Leandro Melo de Sales ... GNU Library General
  Public License ... version 2 or (at your option) any later version", i.e. the
  plugin started as LGPL-2.0+ and was relicensed AGPL-3.0-only on 2 Dec 2026.
  Since Wendell committed the 2015 changes, check provenance before choosing
  anything other than a licence both of you accept.

### 4.6 Linux kernel and PREEMPT_RT

* The kernel is GPL-2.0-only with the Linux-syscall-note for UAPI headers; a
  file may be dual licensed with a permissive licence, and the kernel's
  documentation shows `GPL-2.0 OR Apache-2.0` as an example, with
  `LICENSES/dual/Apache-2.0` available "only to dual license" ([S15]).
* AGPL-3.0-only cannot be combined with GPLv2-only code ([S13]). Apache-2.0
  alone cannot either. So any code that must be built **into the kernel module
  and into user space or firmware** (the shared core of #60) must be GPL-2.0
  compatible *and* usable outside the kernel: dual `GPL-2.0-only OR <permissive>`
  or a GPL-compatible permissive licence (BSD-2-Clause, MIT).
* Upstreaming note: Linux removed the DCCP socket in v6.16 (commit
  `2a63dd0edf38`, [S46]); GMTP's DCCP-derived kernel code can only go into the
  kernel as GPL-2.0.

## 5. Options

Notation in the matrix: **OK** = no known conflict, **Cond.** = works with a
stated condition or risk, **No** = blocked by licence or policy.

| ID | Option | Corresponds to |
| --- | --- | --- |
| **O1** | Status quo of 2 Dec 2026: kernel GPL-2.0-only, all user space AGPL-3.0-only | `LICENSE` today |
| **O2** | GPL-2.0-only everywhere (new `core/` and `lib/` too) | issue option (a), the #60 default |
| **O3a** | Tiered. Kernel code stays GPL-2.0; new original `core/`, `hal/`, `transport/udp`, `libgmtp`, `relayd`, plugin, ports under `GPL-2.0-only OR Apache-2.0` | issue option (b), Apache variant. **Recommended** |
| **O3b** | As O3a with `GPL-2.0-only OR BSD-2-Clause` (or MIT) | issue option (b), BSD variant |
| **O3c** | New code `Apache-2.0` only (no GPL option) | variant to avoid: not usable in the kernel module |
| **O4** | LGPL-2.1-or-later for `libgmtp`/core, GPL-2.0 kernel | issue option (c) |
| **O5** | MPL-2.0 (with GPL secondary-licence compatibility) for core/lib | VLC-for-iOS model |

### 5.1 What each option means

**O1 (status quo).** Simple and strongly reciprocal, but:
(i) AGPL-3.0-only code cannot be linked with GPL-2.0-only kernel code ([S13]), so
the shared-core architecture would need two separate code bases;
(ii) the FSF applies its App Store position to AGPL ([S2]);
(iii) Zephyr/NuttX firmware would become AGPL ([S13], [S14]);
(iv) GStreamer will not take it and proprietary apps cannot load the plugin
([S34], [S14]);
(v) `app/ns-3-dce` and any file that includes GPL-2.0-or-later headers need fixing
(§3.1). The relicense to AGPL was possible only for code Leandro solely owns;
the plugin's 2015 commits are Wendell's, so provenance should be confirmed.

**O2 (GPL-2.0-only everywhere).** Legally clean for the kernel and Linux,
FreeBSD (module), Windows (with the WDK statement) and PREEMPT_RT. But
it blocks the App Store for third-party embedders ([S1], [S2]), makes Zephyr and
NuttX combinations impossible ([S13]), taints FreeRTOS/lwIP firmware with
GPL-2.0, contradicts Google's AOSP policy ([S26]) and fails GStreamer
upstream guidance ([S34]). It also keeps GPL-2.0-only code that includes
`GPL-2.0-or-later` files (they would still allow GPLv3 recipients).

**O3a (recommended).** Existing kernel code remains GPL (it must). All **new**
portable code is original and dual licensed. Recipients choose GPL-2.0 (kernel
module, GPL-2.0-only products) or Apache-2.0 (Apple, Android, Zephyr, NuttX,
Windows, proprietary or permissive apps). Reasons for Apache-2.0 over BSD/MIT:
Zephyr requires Apache-2.0 for inbound code ([S16]); NuttX and AOSP prefer it
([S20], [S26]); GStreamer recognises it ([S35]); it carries an explicit patent
licence and termination clause; and the kernel accepts it **as a dual**
([S15]). Cost: the patent and NOTICE provisions make Apache slightly heavier than
BSD, and a permissive licence lets others make closed forks (see §6 for the
protections that remain). Because the licence is dual, Apache-2.0's
incompatibility with GPLv2 does not matter: kernel builds use the GPL option.

**O3b (BSD-2-Clause or MIT instead).** Same structure and simplest text;
BSD-2-Clause is FreeBSD's preferred licence ([S24]) and BSD/MIT are GPL
compatible on their own ([S13] lists the BSD/MIT family as compatible with
GPLv2 and GPLv3), so a dual is optional. Downsides: no express patent
licence; Zephyr in-tree would need a Board exception ([S16]); NuttX/ASF
prefers Apache for new code ([S20]).

**O3c (Apache-2.0-only).** Not recommended: Apache-2.0 alone cannot be combined
with GPL-2.0-only kernel code ([S13]), and the kernel accepts Apache only as one
side of a dual ([S15]), which breaks the shared-core goal.

**O4 (LGPL-2.1-or-later for the library).** Fits GStreamer ([S34]) and
desktop Linux. But Google's AOSP policy explicitly avoids LGPL for
static system images ([S26]); on iOS the re-link and "no further restriction"
conditions are contested ([S2]; VLC uses LGPL for its kit libraries but
publishes its app under MPL/GPL, [S6]); static linking into RTOS firmware drags
the combined-work and re-link duties into every product. It is a reasonable
desktop-only choice, a poor one for the "every platform" goal.

**O5 (MPL-2.0).** File-level copyleft that keeps improvements to GMTP files
open while allowing larger works; it is the licence VideoLAN used for the App
Store ([S5], [S7]) and the MPL FAQ explains the GPL secondary-licence
compatibility ([S39]). Downsides: Zephyr's module policy asks for a
"permissive OSI-compliant" main licence ([S18]), and AOSP/NuttX/ASF treat MPL
as a weak-copyleft third-party licence rather than a preferred one. A good
choice if keeping copyleft on relay and UCC code matters more than embedded
adoption (see the mixed variant in §6).

### 5.2 Decision matrix

Rows are the targets in epic #58; no weights are applied, because the weights
are your call.

| Criterion | O1 status quo | O2 GPL-2.0-only | O3a GPL OR Apache | O3b GPL OR BSD / BSD | O3c Apache-only | O4 LGPL-2.1+ | O5 MPL-2.0 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Shared core usable by kernel module and user space | **No** (AGPL vs GPLv2, [S13]) | OK | OK | OK | **No** ([S13], [S15]) | OK (LGPL-2.1 is GPLv2-compatible, [S13]) | Cond. (needs the secondary-licence clause, [S39]) |
| Apple App Store (third-party embedders) | **No** ([S2]) | **No** ([S1]) | OK (Apache option) | OK | OK | Cond. (contested, [S2], [S6]) | OK ([S5], [S7]) |
| Android apps and OEM images | Cond. (own apps only) | **No** for OEM userspace ([S26]) | OK ([S26]) | OK ([S26]) | OK | **No** ([S26] avoids LGPL) | Cond. |
| Zephyr / NuttX firmware | **No** (forces AGPL on firmware, [S13], [S14]) | **No** ([S13]) | OK | OK (Zephyr in-tree needs exception, [S16]) | OK | Cond. (re-link duty; Apache vs LGPL-2.1: needs review) | Cond. ([S18]) |
| FreeRTOS, lwIP firmware | Cond. (firmware becomes AGPL) | Cond. (firmware becomes GPL-2.0) | OK | OK | OK | Cond. | OK |
| FreeBSD (KLD or user space) | OK as module ([S24]) | OK as module ([S24]) | OK | OK (preferred, [S24]) | OK | OK as module | OK |
| Windows user space | OK (copyleft duties apply) | OK | OK | OK | OK | OK | OK |
| Windows kernel driver (WDK) | Cond. (AGPL driver unusual; WDK statement, [S32]) | Cond. (WDK statement, [S32]) | OK (Apache option) | OK | OK | Cond. | OK |
| GStreamer plugin: upstream and proprietary-app use | **No** ([S34], [S14]) | **No** ([S34]) | Cond. (upstream needs LGPL option, [S34]; Apache known since 1.22, [S35]) | Cond. | Cond. | **OK** ([S34]) | Cond. |
| Reciprocity (protects against closed forks) | **High** (AGPL even over a network) | High | Low for new code, high for the legacy kernel code | Low | Low | Medium (library-level) | Medium (file-level) |
| Relicensing effort on existing code | None (already declared) | None | No relicensing of G1/G2; clean-room or consent for new code (§6) | Same | Same | Same | Same |
| Legal complexity / need for lawyer | Medium (AGPL, ns-3, headers) | Low | Medium (provenance gate) | Medium | Medium | Medium | Medium |
| Count of "No" | 4 | 4 | 0 | 0 | 1 | 1 | 0 |

(The "No" count is shown for orientation only. O3a, O3b and O5 have no blocked
target; O3a and O3b are ahead of O5 on Android and embedded fit, and O5 is ahead
on reciprocity.)

## 6. Recommendation

### 6.1 Proposed licence map (O3a)

| Path / component | Licence | Notes |
| --- | --- | --- |
| Legacy `gmtp/`, `app/kernel_modules/`, kernel registration patches | Unchanged: per-file `GPL-2.0-only` / `GPL-2.0-or-later` as the files already say; add the missing SPDX tags | Cannot be relicensed without third-party consent (G1, G2) or authors' consent (G4, G5). Keep `MODULE_LICENSE("GPL")`. |
| New Linux kernel adapter `os/linux/kernel/` (glue to `sk_buff`, timers, netfilter) | `GPL-2.0-only` | Kernel-API code; fine as is. |
| `core/`, `hal/`, `transport/udp/` | `GPL-2.0-only OR Apache-2.0` | Only after the provenance gate (§6.2). |
| `lib/libgmtp/`, `relayd/`, `os/{windows,freebsd,apple,android,zephyr,embedded}/` user-space and port code, `tests/`, demos | `GPL-2.0-only OR Apache-2.0` | Windows kernel driver, FreeBSD KLD follow their OS rules (§4). |
| `gst/gst-gmtp/` | `GPL-2.0-only OR Apache-2.0`; or `LGPL-2.1-or-later OR Apache-2.0` if you want upstream GStreamer | Set `GST_LICENSE` to a known string (`"Apache 2.0"` or `"LGPL"`). Needs provenance review of the 2015 Wendell commits. |
| Wire-format constants in the spec (#62) and public headers | Defined from the spec, same licence as `core/` | Do **not** include `uapi/linux/gmtp.h` or `app/include/gmtp.h` from permissive code. |
| `app/ns-3-dce`, `app/vm-wendell`, experiment tooling | Review per file; GPL-2.0-only/-or-later where it links ns-3 | ns-3 is GPLv2 ([S37]). |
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
   the HAL contract and do not paste from `gmtp/` G1/G2 files. Both are AI agents
   that have read the repository, so independence cannot be proven by
   separation of people. Mitigations: a per-file provenance note (spec section
   it implements), the similarity scan in CI against Linux `net/dccp` (reuse
   `licensing-lineage-scan.py` logic with a lower threshold for new code), and
   human review of any hit.
3. **G4/G5 reuse only with consent.** Reusing relay, UCC or hash-table logic
   from `gmtp-inter/` and `hash/` needs a written relicensing grant from the
   copyright holders (Wendell, Mario Menezes, UFAL if applicable). I have not
   contacted anyone; outreach needs your explicit approval.
4. **Inbound policy.** SPDX tag on every new file
   (`GPL-2.0-only OR Apache-2.0`), DCO sign-off ([S40]) and the REUSE
   specification ([S41]) checked in CI; copyright lines name the actual author.
5. **Human authorship.** A growing share of the new code is written by AI
   agents. The US Copyright Office concluded in January 2025 that prompts alone
   do not give enough control over expression to establish human authorship
   ([S43]); the position in Brazil was not researched. Material without a human
   author may not be copyrightable, which weakens any licence on it. A lawyer
   should advise on documenting human selection, review and arrangement.
6. **Lawyer review** of the finished map before the first release (cost
   forecast and your approval first).

### 6.3 Immediate follow-ups after your decision (not done in this PR)

* Record the decision on #60 and remove `needs-decision`.
* One housekeeping PR: SPDX tags for the 26 untagged files and the six
  registration headers (kernel files: `GPL-2.0-only` or the "or later" the text
  states; UAPI headers: `GPL-2.0 WITH Linux-syscall-note`, per [S15]); fix
  the `LICENSE` wording for `app/ns-3-dce`; decide the plugin's `GST_LICENSE`.
* Add a trademark policy for the name and logo "GMTP" (a permissive licence
  does not grant trademark rights; Apache-2.0 expressly does not).
* Update docs/platforms licence sections (#75, #84, #89, #94, #100, #104, #111).

## 7. Risks and what this report did not verify

* The App Store position rests on the FSF's 2010 analysis and the VLC/GNU Go
  history; Apple has changed its terms since and has not publicly said whether
  GPL is allowed. I did not re-read the current App Store Review Guidelines or
  the Apple Developer Program License Agreement (the latter needs a login).
* I did not analyse Google Play, Microsoft Store, F-Droid or Linux distribution
  policies.
* The lineage scan is exact-line matching on the 5.4.21 archive tree. It
  cannot see renamed variables, reordered code or code derived from other
  kernel versions (4.9.50 and 5.4.21 were compared only by authorship, not
  by diff). Treat the percentages as lower bounds for G2.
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
| D2 | Keep or revise the 2 Dec 2026 AGPL-3.0-only rule for user space | Revise: AGPL is incompatible with the kernel module, App Store and Zephyr/NuttX (§4) |
| D3 | GStreamer plugin: upstream-able LGPL option or the same dual licence | Same dual licence now; add `LGPL-2.1-or-later` only if you want upstream inclusion |
| D4 | Copyleft or permissive for relay and UCC (G4)? | Permissive with consent from the holders; MPL-2.0 for G4 if reciprocity matters more |
| D5 | Authorise approaching Wendell Silva Soares, Mario Menezes and UFAL's NIT about relicensing consent (no contact made) | Yes, in your own words, naming recipients and text |
| D6 | Authorise a lawyer review and a cost forecast (no spend made) | Yes, before the first release |
| D7 | Housekeeping PR for SPDX tags, ns-3 licence wording and `GST_LICENSE` | Yes |

After D1-D4, the decision is recorded on #60 (acceptance criterion 2 of #92).

## 9. Sources (all checked 2 Dec 2026)

Status = HTTP status returned to the `curl`/WebFetch check from the box on
2 Dec 2026. `gnu.org`, `github.com` blob pages and `planalto.gov.br` rate-limit or
block automated requests intermittently; a 403/429/503 on a re-check is not
evidence that the page is missing. "Read" = the passage cited was read from the page text (not only a
search snippet).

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
| S16 | Zephyr Project Charter (14, IP policy), 17 Mar 2025: <https://zephyrproject.org/wp-content/uploads/2025/04/zephyr_charter_031725a.pdf> | 200, search extract |
| S17 | Zephyr `doc/contribute/external.rst`: <https://raw.githubusercontent.com/zephyrproject-rtos/zephyr/main/doc/contribute/external.rst> | 200, read |
| S18 | Zephyr `doc/develop/modules.rst` (module licensing): <https://raw.githubusercontent.com/zephyrproject-rtos/zephyr/main/doc/develop/modules.rst> | 200, read |
| S19 | Zephyr, "Licensing of Zephyr Project components": <https://docs.zephyrproject.org/latest/LICENSING.html> | 200, read |
| S20 | Apache NuttX, "Licensing": <https://nuttx.apache.org/docs/latest/introduction/licensing.html> | 200, read |
| S21 | FreeRTOS-Kernel `LICENSE.md` (MIT): <https://raw.githubusercontent.com/FreeRTOS/FreeRTOS-Kernel/main/LICENSE.md> | 200, read |
| S22 | lwIP `COPYING` (BSD-3-Clause): <https://raw.githubusercontent.com/lwip-tcpip/lwip/master/COPYING> (project page: <https://savannah.nongnu.org/projects/lwip/>) | 200, read |
| S23 | RIOT `LICENSE` (LGPL-2.1): <https://raw.githubusercontent.com/RIOT-OS/RIOT/master/LICENSE> | 200, read |
| S24 | FreeBSD Licensing Policy: <https://docs.freebsd.org/en/articles/license-guide/> | 200, read via search extract |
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
| S35 | GStreamer `gst/gstplugin.c` (`known_licenses`, "Apache 2.0 ... Since: 1.22"): <https://gitlab.freedesktop.org/gstreamer/gstreamer/-/raw/main/subprojects/gstreamer/gst/gstplugin.c> | 200, read |
| S36 | Older GStreamer `gstplugin.c` (refuses plugins with an invalid licence), mirror: <https://raw.githubusercontent.com/Xilinx/gstreamer/master/gst/gstplugin.c> | 200, read |
| S37 | ns-3 project, "About" (GNU GPLv2): <https://www.nsnam.org/about/> | 200, read |
| S38 | SPDX 2.3.1 Annex D, licence expressions (`OR`, `AND`, `WITH`): <https://spdx.github.io/spdx-spec/v2.3.1/SPDX-license-expressions/> | 200, read |
| S39 | Mozilla, MPL 2.0 FAQ (Larger Work, Secondary Licenses): <https://www.mozilla.org/en-US/MPL/2.0/FAQ/> | 200, read |
| S40 | Developer Certificate of Origin: <https://developercertificate.org/> | 200 |
| S41 | REUSE specification: <https://reuse.software/spec-3.3/> | 200 |
| S42 | Lei 9.609/1998 (Brazil, software law), arts. 2, 4, 6: <https://www.planalto.gov.br/ccivil_03/leis/l9609.htm> | Read via WebFetch; `curl` from the box failed (TLS/connection error), so treat as "blocked for curl, readable" |
| S43 | US Copyright Office, "Copyright and Artificial Intelligence, Part 2: Copyrightability" (Jan 2025): <https://copyright.gov/ai/Copyright-and-Artificial-Intelligence-Part-2-Copyrightability-Report.pdf> | 200, read ("prompts alone, however, at this stage ...") |
| S44 | RFC 5348, TCP Friendly Rate Control (TFRC): <https://www.rfc-editor.org/rfc/rfc5348> | 200 |
| S45 | IETF Trust Legal Provisions (code components, Revised BSD): <https://trustee.ietf.org/documents/trust-legal-provisions/tlp-5/> | 200, read |
| S46 | Linux commit `2a63dd0edf38`, "net: Retire DCCP socket." (from the OS study, `cro/reports/os-support-study.md` in `leandromsales/bot-gmtp`): <https://github.com/torvalds/linux/commit/2a63dd0edf388802074f1d4d6b588a3b4c380688> | 200 |

Repository evidence: `LICENSE`, `COPYING.GPL-2.0`, `COPYING.AGPL-3.0`,
commit `a8fbd2059`, `gmtp/` headers, `linux/host/old/linux-5.4.21/net/{dccp,gmtp}`,
`git shortlog`/`git blame` on `origin/main` at `1b37d38fa`.

## Appendix A. Lineage scan, per file

Generated with `python3 docs/decisions/licensing-lineage-scan.py --markdown`
from the repository root at `1b37d38fa`. `host/net/gmtp` symlinks most files to
`common/net/gmtp`; only `gmtp.h`, `ipv4.c` and `proto.c` are separate. The
ns-3 copies under `gmtp/ns3/` are near-identical and not listed separately.

| File | LoC | Sig. lines | DCCP-like | TCP-only control | SPDX tag |
| --- | ---: | ---: | ---: | ---: | --- |
| `common/net/gmtp/gmtp-inter/build.c` | 675 | 410 | 2% | 0% | none |
| `common/net/gmtp/gmtp-inter/gmtp-inter.c` | 492 | 249 | 4% | 0% | none |
| `common/net/gmtp/gmtp-inter/gmtp-inter.h` | 214 | 117 | 0% | 0% | none |
| `common/net/gmtp/gmtp-inter/hash-inter.c` | 261 | 135 | 0% | 0% | none |
| `common/net/gmtp/gmtp-inter/hash-inter.h` | 201 | 90 | 0% | 2% | none |
| `common/net/gmtp/gmtp-inter/input-inter.c` | 821 | 464 | 0% | 0% | none |
| `common/net/gmtp/gmtp-inter/mcc-inter.c` | 116 | 42 | 0% | 0% | none |
| `common/net/gmtp/gmtp-inter/mcc-inter.h` | 40 | 15 | 0% | 0% | none |
| `common/net/gmtp/gmtp-inter/output-inter.c` | 417 | 218 | 1% | 0% | none |
| `common/net/gmtp/gmtp-inter/relay.c` | 120 | 58 | 0% | 0% | none |
| `common/net/gmtp/gmtp-inter/ucc.c` | 356 | 183 | 2% | 0% | none |
| `common/net/gmtp/gmtp-inter/ucc.h` | 59 | 34 | 2% | 0% | none |
| `common/net/gmtp/gmtp_compat.h` | 177 | 79 | 24% | 2% | GPL-2.0 |
| `common/net/gmtp/gmtp_hashtables.c` | 282 | 114 | 7% | 1% | none |
| `common/net/gmtp/gmtp_hashtables.h` | 51 | 22 | 4% | 4% | none |
| `common/net/gmtp/hash.h` | 14 | 3 | 0% | 0% | GPL-2.0-only |
| `common/net/gmtp/hash/client.c` | 152 | 68 | 0% | 0% | none |
| `common/net/gmtp/hash/hash.c` | 158 | 72 | 5% | 0% | none |
| `common/net/gmtp/hash/hash.h` | 218 | 90 | 2% | 1% | GPL-2.0-only |
| `common/net/gmtp/hash/hash_client.c` | 201 | 85 | 1% | 1% | none |
| `common/net/gmtp/hash/hash_server.c` | 284 | 152 | 3% | 0% | none |
| `common/net/gmtp/input.c` | 951 | 434 | 28% | 0% | GPL-2.0-or-later |
| `common/net/gmtp/mcc.h` | 22 | 8 | 25% | 0% | GPL-2.0-or-later |
| `common/net/gmtp/mcc/loss_interval.c` | 194 | 75 | 82% | 0% | none |
| `common/net/gmtp/mcc/loss_interval.h` | 60 | 19 | 63% | 0% | none |
| `common/net/gmtp/mcc/mcc_equation.c` | 713 | 587 | 98% | 0% | none |
| `common/net/gmtp/mcc/mcc_input.c` | 298 | 132 | 40% | 0% | none |
| `common/net/gmtp/mcc/mcc_proto.c` | 38 | 9 | 77% | 0% | none |
| `common/net/gmtp/mcc/mcc_proto.h` | 59 | 23 | 82% | 0% | none |
| `common/net/gmtp/mcc/packet_history.c` | 362 | 142 | 70% | 0% | none |
| `common/net/gmtp/mcc/packet_history.h` | 115 | 30 | 83% | 0% | none |
| `common/net/gmtp/minisocks.c` | 240 | 95 | 44% | 1% | GPL-2.0-or-later |
| `common/net/gmtp/output.c` | 909 | 459 | 32% | 0% | GPL-2.0-or-later |
| `common/net/gmtp/sockopt.c` | 228 | 121 | 36% | 0% | GPL-2.0-or-later |
| `common/net/gmtp/timer.c` | 354 | 161 | 42% | 0% | GPL-2.0-or-later |
| `host/net/gmtp/gmtp.h` | 333 | 176 | 25% | 0% | GPL-2.0-only |
| `host/net/gmtp/ipv4.c` | 1507 | 730 | 42% | 0% | GPL-2.0-or-later |
| `host/net/gmtp/proto.c` | 1473 | 733 | 34% | 0% | GPL-2.0-or-later |

| Group | Files | LoC | Sig. lines | DCCP-like |
| --- | ---: | ---: | ---: | ---: |
| G1 `mcc/` (TFRC/CCID3 lineage) | 9 | 1,861 | 1,025 | 84% |
| G2 socket core | 9 | 6,172 | 2,988 | 35% |
| G4 `gmtp-inter/` (relay, UCC) | 12 | 3,772 | 2,015 | 1% |
| G5 hash tables | 8 | 1,360 | 606 | 3% |
| **Total** | 38 | 13,165 | 6,634 | 29% |

SPDX tally behind §3.1: `GPL-2.0` or `GPL-2.0-only` on 4 files
(`gmtp_compat.h`, `hash.h`, `hash/hash.h`, `host/gmtp.h`); `GPL-2.0-or-later` on 8
(`input.c`, `mcc.h`, `minisocks.c`, `output.c`, `sockopt.c`, `timer.c`, `ipv4.c`,
`proto.c`); no tag on 26; total 38.
