# Decision record: Windows extension mechanisms for GMTP (W1 to W14), NDIS evaluation and rejection of LSP and TDI

| Field | Value |
| --- | --- |
| Issue | [#81](https://github.com/leandromsales/gmtp/issues/81) (Windows strategy C4), part of [#58](https://github.com/leandromsales/gmtp/issues/58) |
| Revision | v2, 2026-12-02: addresses GMTP-REV review v1 of PR #126 (items 1 to 13), reviewed commit `b182705c1b25ccf2e7f6348c2da77b25c49e86b4` |
| Status | **Accepted** for W4 (LSP) and W8 (TDI): excluded. **Provisional** for W7 (NDIS): not pursued, pending the time-boxed spike in section 5 |
| Date | 2026-12-02 (America/Maceio, UTC-3) |
| Author | GMTP-CRO, for Leandro Melo de Sales |
| Basis | GMTP-CRO OS support study, `cro/reports/os-support-study.md` in `leandromsales/bot-gmtp` at commit `a41f7b5fe33f230e431b115351167799ebb3ac75` (sections 4.2 to 4.5), re-checked against Microsoft Learn on 2026-12-02 |
| GMTP code inspected | `leandromsales/gmtp` `main` at `1b37d38fa474caec1fe424f5e41ea8810c49e2e1` |

All Microsoft Learn and GitHub pages listed in [References](#references) were opened on 2026-12-02. Quotations are copied from those pages. Statements marked **[assessment]** are engineering judgement, not measurements. No Windows experiment has been run for this record, and no money was spent.

## 1. Question

Leandro asked that no Windows mechanism be skipped silently. This record lists every mechanism considered in the study (W1 to W9) and five further current Windows packet-path mechanisms that a reader will ask about (W10 to W14, section 3.1), gives a decision for each with its evidence and the condition that would reopen it, evaluates the NDIS route (W7) against WSK plus WFP (W5 plus W6), and formally rejects the two deprecated mechanisms, Layered Service Providers (LSP, W4) and the Transport Driver Interface (TDI, W8).

## 2. What GMTP needs from an operating system

GMTP today is a Linux kernel transport (`gmtp/host/net/gmtp/ipv4.c`, `gmtp/common/net/gmtp/gmtp-inter/`):

1. a receive hook for its IP protocol number (`inet_add_protocol`; IANA protocol 100 since [#59](https://github.com/leandromsales/gmtp/issues/59), with the experimental value kept only as a compatibility option);
2. a socket type for applications (`inet_register_protosw`, `SOCK_GMTP`);
3. on-path packet hooks for relays (GMTP-Inter, netfilter `PRE_ROUTING`, `LOCAL_IN`, `LOCAL_OUT`, `POST_ROUTING`).

On Windows, no documented interface lets a third party add a transport inside Microsoft's TCP/IP driver (`tcpip.sys`); the study found none, and a third-party article describes the interface between `afd.sys` and `tcpip.sys` as undocumented [R16]. Every option below therefore re-creates one or more of these three needs beside `tcpip.sys` or above it.

**GMTP over UDP.** The program's product route (W1) encapsulates GMTP in UDP, specified in [#62](https://github.com/leandromsales/gmtp/issues/62) and PR [#125](https://github.com/leandromsales/gmtp/pull/125) (open when this record was revised). Under UDP encapsulation each kernel route changes **[assessment]**: a W5 driver would use WSK datagram sockets instead of raw IP; a W6 callout would filter the transport and ALE layers instead of the IP-packet layers; an NDIS driver would additionally have to parse UDP (and IP) itself, which strengthens the conclusion of section 4.3. The UDP route reaches Windows without any of these drivers (W1), so the kernel routes only matter for wire compatibility with IP-protocol GMTP (a relay on the same path as Linux GMTP-Inter) and for kernel-level performance.

## 3. Decision table (W1 to W9)

| ID | Mechanism | Decision | Evidence | Revisit when |
| --- | --- | --- | --- | --- |
| W1 | User-mode library or service over UDP | **Pursue** (primary product route, [#76](https://github.com/leandromsales/gmtp/issues/76)) | Standard Winsock, no driver, no administrator rights. Same design as MsQuic, whose user-mode applications "use `msquic.dll`" while Windows itself ships `msquic.sys` [R15] | n/a (baseline) |
| W2 | User mode over raw IP sockets | **Pursue for testing and interoperability only** ([#77](https://github.com/leandromsales/gmtp/issues/77)) | Raw sockets can carry "an experimental protocol that is not directly supported by the Winsock service provider"; "only members of the Administrators group can create sockets of type SOCK_RAW"; "all applications listening for a specific protocol will receive all packets received for this protocol" and this "is also not suitable for high-performance applications" [R1] | Never as a product route while it needs administrator rights |
| W3 | Winsock 2 SPI base transport provider | **Pursue later** on top of W1, W2 or W5 ([#80](https://github.com/leandromsales/gmtp/issues/80)) | Transport providers are installed in the Winsock catalog with `WSCInstallProvider` [R3]; the provider model itself is described in [R2]. Gives unmodified applications `socket(AF_INET, SOCK_GMTP, IPPROTO_GMTP)`. The `WSCInstallProvider` page [R3] carries the LSP deprecation banner (see W4); base transport providers are not declared deprecated in the pages read, but the SPI is a legacy-era interface **[assessment]** | If Microsoft deprecates base providers, or if the modern app models cannot load them (not verified) |
| W4 | Layered Service Provider (LSP) | **Rejected** | "Layered Service Providers are deprecated. Starting with Windows 8 and Windows Server 2012, use Windows Filtering Platform." [R4]. An LSP also only layers over an existing base protocol, so it cannot introduce a new transport by itself [R4] | Not reopened. A Microsoft reversal of the deprecation would be required |
| W5 | Kernel protocol driver on Winsock Kernel (WSK) | **Pursue on demand** ([#78](https://github.com/leandromsales/gmtp/issues/78)) | Microsoft's raw-socket page says that to avoid raw-socket limits "it may be required to write a Windows network protocol driver" and that on Windows Vista and later WSK can be used for it [R1]. WSK is the kernel-mode socket interface that replaces TDI clients [R6] | Started only with a funded need and Leandro's approval of signing costs (section 6) |
| W6 | Windows Filtering Platform (WFP) callout driver | **Pursue on demand** for Windows relays ([#79](https://github.com/leandromsales/gmtp/issues/79)) | Callouts support "Deep Inspection", "Packet Modification" ("modification and reinjection of the network packet headers or data") [R7]; WFP has filtering layers "at key points in the TCP/IP stack" [R8]; `FwpsInjectNetworkSendAsync0` injects IP packets [R9] | Same as W5 |
| W7 | NDIS protocol or filter driver | **Not pursued (provisional)**; spike defined in section 5 | See section 4 | Spike result shows a clear advantage over W5 plus W6 (section 5.4) |
| W8 | TDI transport or TDI filter | **Rejected** | "TDI isn't supported in Microsoft Windows versions after Windows Vista. Use Windows Filtering Platform or Winsock Kernel instead." [R6]; "The TDI feature is deprecated and will be removed in future versions of Microsoft Windows." [R5][R10]. TDI is **unsupported and deprecated, not removed**: the rejection rests on Microsoft's support statement. A compatibility driver for legacy TDI clients and filters (TDX) is documented on Vista and later in a third-party article [R16] | Not reopened |
| W9 | WSL 2 (Linux kernel in a managed VM) | **Pursue for demos** ([#82](https://github.com/leandromsales/gmtp/issues/82)) | `.wslconfig` accepts a custom `kernel` and networking modes including NAT and mirrored [R11]. Runs the existing Linux GMTP unchanged; it is not a native Windows implementation | Whether IP-protocol GMTP packets cross WSL networking is still **not verified**; #82 must test it |

### 3.1 Other mechanisms considered (W10 to W14)

These were not in the study's W1 to W9 list. They were added after review so that no current Windows packet-path mechanism is skipped silently. Licences are read from each project's own files; GitHub's licence API reports `NOASSERTION` for Wintun and WinDivert. Fit judgements are **[assessment]**.

| ID | Mechanism | Decision | Evidence | Licence | Fit for GMTP **[assessment]** | Revisit when |
| --- | --- | --- | --- | --- | --- | --- |
| W10 | Wintun (layer 3 TUN adapter) | **Not pursued as a transport route; candidate helper** for a user-mode relay or gateway that must inject or read IP packets without writing a driver | "a layer 3 TUN driver for Windows 7, 8, 8.1, 10, and 11 ... intended to be useful to a wide variety of projects that require layer 3 tunneling devices with implementations primarily in userspace"; used through `wintun.dll`; packets are "layer 3 IPv4 or IPv6" [R28] | Source GPLv2; prebuilt binaries from wintun.net under "a more permissive license" whose text this record did not read [R28] | A virtual adapter carries packets for a tunnel, so a GMTP relay could present IP-protocol GMTP (IANA protocol 100) traffic as a virtual interface. It does not give GMTP a socket type and does not intercept traffic of the physical adapters | A relay or VPN-style gateway for IP-protocol GMTP is funded, and the binary licence has been read |
| W11 | WinDivert (user-mode packet divert over a WFP-based driver) | **Candidate for W2/W6-like prototypes** (user-mode relay or raw-IP experiments); not a product dependency until licence and signing are checked | "user-mode packet interception library ... capturing/modifying/dropping of network packets sent to/from the Windows network stack", with re-injection, at the network layer (`WINDIVERT_LAYER_NETWORK`, `WINDIVERT_LAYER_NETWORK_FORWARD`); the calling application "must have Administrator privileges" [R29] | Dual-licensed LGPLv3 or GPLv2 at the user's choice [R29] | Gives a relay a W6-like on-path hook from user mode, so GMTP does not write or sign its own kernel driver; Administrator-only, and the signing and maintenance of its driver are WinDivert's, not GMTP's. Whether its driver is signed for current Windows releases was **not verified** | A user-mode Windows relay prototype is started (#79 scope), after checking the signing state of the WinDivert driver |
| W12 | XDP for Windows (`xdp-for-windows`) | **Not pursued** | "designed to enable fast, programmable networking on Windows by bypassing most of the traditional OS networking stack"; hooks into the networking stack at the NDIS layer, AF_XDP sockets for user mode, administrators only [R30]. The FAQ says it is tested on Windows Server 2022 and 2025 and "there is no plan to ship XDP as a part of Windows" [R31] | MIT (GitHub licence API) | A high-rate raw packet path, not a transport hook: GMTP would have to re-implement IP handling like W7, and it is not in-box. Relevant only for an extreme-rate relay on Windows Server | A GMTP relay on Windows Server needs rates the WFP route cannot reach, measured |
| W13 | eBPF for Windows (`ebpf-for-windows`) | **Not pursued** | "allows existing eBPF toolchains and APIs familiar in the Linux ecosystem to be used on top of Windows"; programs attach to a fixed set of hooks and helpers that "will be added over time" [R32] | MIT (GitHub licence API) | eBPF programs are verified, restricted programs attached to existing hooks, so they cannot register a new transport or socket type. They could in principle observe or filter packets for a relay at supported hooks | Hooks and helpers appear that allow packet rewriting and reinjection for an IP protocol the stack does not know |
| W14 | NetAdapterCx (Network Adapter WDF Class Extension) | **Out of scope** | "enables you to write a KMDF-based client driver for a Network Interface Controller (NIC)"; it "still works behind the scenes with NDIS" [R33] | Part of the Windows Driver Kit | A NIC-driver framework, not a transport or packet-interception hook | Never, unless GMTP gets its own virtual NIC |

## 4. Evaluation of NDIS (W7) against WSK plus WFP (W5 plus W6)

### 4.1 What NDIS offers

1. **Protocol drivers.** "A network protocol, which is the highest driver in the Network Driver Interface Specification (NDIS) hierarchy of drivers, is often used as the lowest-level driver in a transport driver that implements a transport protocol stack, such as a TCP/IP stack." At its upper edge "a transport protocol driver has a private interface to a higher-level driver" [R12].
2. **Filter drivers.** "NDIS 6.0 introduced NDIS filter drivers. Filter drivers can monitor and modify the interaction between protocol drivers and miniport drivers." [R13]. A modifying filter can originate traffic: "Filter drivers can initiate send requests or filter send requests that overlying drivers initiate", using `NdisFSendNetBufferLists` [R14]. Filters are installed per network service through an INF file and the `INetCfg` interfaces [R17].
3. **Samples.** Microsoft's connection-less protocol sample "supports sending and receiving raw Ethernet frames using `ReadFile`/`WriteFile` calls from user-mode. It only receives frames with a specific EtherType field" [R18]. The `ndislwf` filter sample is "a do-nothing pass-through NDIS 6 filter driver" that "could originate new packets to send or receive" [R19].

### 4.2 Consequences for GMTP

| Criterion | NDIS protocol or filter driver (W7) | WSK protocol driver plus WFP callouts (W5 plus W6) |
| --- | --- | --- |
| Layer the driver sees | Link-layer frames (`NET_BUFFER_LIST`s between protocol and miniport drivers) [R13][R14] | IP packets and sockets: WFP layers inside the TCP/IP stack [R8]; WSK sockets including `SOCK_RAW` [R25] |
| IP work GMTP must re-implement | Ethernet and VLAN parsing, IPv4 header validation and checksums, fragmentation and reassembly, routing and neighbour resolution for packets it originates **[assessment]** | None of the above: `tcpip.sys` keeps doing IP; GMTP handles only its own header **[assessment]** |
| Coexistence with `tcpip.sys` | The `ndisprot` sample selects frames by EtherType [R18]; a GMTP protocol driver would have to accept EtherType 0x0800, which `tcpip.sys` also receives, so both stacks see the same frames. How `tcpip.sys` reacts to an IP protocol it does not know (for example ICMP "protocol unreachable") is **not documented in the pages read** and must be measured | Sanctioned path for new protocol drivers [R1] and for packet interception [R4][R6] |
| Application interface | Private interface (IOCTL or `ReadFile`/`WriteFile`) [R12][R18]; `socket()` needs a W3 provider on top | Same: private interface or W3 provider |
| Relay role (GMTP-Inter) | Possible in a modifying filter, but the filter sees every frame on every bound adapter **[assessment]** | WFP is the documented counterpart of on-path hooks: inspection, modification, reinjection [R7][R9] |
| Installation and operations | INF network service, `INetCfg`, per-adapter bindings; a mandatory filter that fails to load tears down the adapter stack [R17][R20] | Driver service plus WFP filter registration; no per-adapter binding **[assessment]** |
| Signing and distribution | Same kernel-mode signing rules as any driver (section 6) | Same |
| Stability risk | A bug in a filter on the data path affects all traffic on the adapter, not only GMTP **[assessment]** | A bug in the callout affects traffic matched by its filters **[assessment]** |
| Performance | **Unknown** (no measurement) | **Unknown** (no measurement) |

### 4.3 Provisional conclusion

NDIS offers no capability GMTP needs that WSK plus WFP lacks, and it adds IP-layer work and operational risk **[assessment]**. The study reached the same view (W7: "more work than W5+W6 for no clear gain"). Because performance has not been measured, the decision is provisional and the spike in section 5 defines the evidence that would overturn it.

## 5. Time-boxed spike (defined, not yet run)

The issue asks for a feasibility spike. It cannot run yet: it needs a Windows VM with test signing, the WSK baseline from [#78](https://github.com/leandromsales/gmtp/issues/78), a WFP baseline from [#79](https://github.com/leandromsales/gmtp/issues/79) (or the minimal callout defined in section 5.1), and the Windows test lab tracked in [#85](https://github.com/leandromsales/gmtp/issues/85). Issue #81 itself lists only #78 as a dependency; #79 and #85 should be added to it by GMTP-CEO or GMTP-CRO. The plan below is fixed now so that the result is decided by data, not preference.

### 5.1 Set-up (zero spend)

1. Windows VM with test signing enabled. Microsoft documents test signing and the temporary ways to disable load-time signature enforcement for development and testing [R21]. **Secure Boot must be off** in the VM firmware: `bcdedit -set TESTSIGNING ON` fails with "The value is protected by Secure Boot policy and cannot be modified or deleted" otherwise, and "BitLocker may also affect your ability to modify this setting" [R26], so BitLocker is off or suspended. No certificate purchase is needed.
2. Build from the Microsoft samples: `ndislwf` modified to recognise IPv4 frames whose protocol field is the GMTP number [R19]. Baseline: the WSK plus WFP prototype from #78 and #79 or, if #79 is not ready, a minimal WFP callout built inside the spike that diverts the same frames; the choice is recorded in the results.
3. Protocol number: the spike uses the value the Linux peer is built with: **100** by default since [#59](https://github.com/leandromsales/gmtp/issues/59), or the experimental compatibility value if the peer was built with it. Both endpoints and both prototypes must use the same value, and the value is recorded in the results section.
4. Encapsulation: the spike tests **native IP-protocol framing**, not GMTP over UDP. Reason: UDP encapsulation (#62, PR #125) needs no driver on Windows (W1), so the only open question for a driver is the native-IP path, which is also the only path that interoperates with unmodified Linux GMTP-Inter relays and where an NDIS driver would differ from WSK plus WFP at all.
5. Peer: the Linux kernel GMTP from this repository in a second VM on the same virtual switch.
6. Time box: 5 working days of GMTP-CTO effort, then stop and report, whatever the state.

### 5.2 Questions the spike must answer

1. Can a filter capture and inject GMTP frames (receive from the Linux peer, answer it) without `tcpip.sys` interfering, and what does `tcpip.sys` emit when it also sees those frames?
2. Lines of code and number of NDIS or WFP entry points each prototype needs for the same GMTP echo exchange.
3. Throughput and per-packet CPU cost for a fixed GMTP data stream at the same packet size, NDIS filter versus WSK plus WFP, with the repetitions required by section 5.4.
4. Behaviour with memory integrity (HVCI) enabled [R22], and with Driver Verifier on. Because test signing is on (section 5.1), the HVCI measurement is taken **under test signing**; Microsoft's HVCI page does not describe that combination, so the results must say so and not claim production behaviour **[assessment]**.

### 5.3 Outputs

1. Spike code under `os/windows/ndis/`, building in CI, as required by the issue.
2. A results section appended to this record with the raw numbers and the commit SHA.

### 5.4 Decision rule (fixed before the spike runs; GMTP-REV adjusted the proposed thresholds)

Gates are evaluated first. Performance is considered only if every gate passes for the NDIS prototype.

1. **Hard gates (all required).**
   1. Both prototypes complete the same GMTP echo exchange with the Linux peer.
   2. Zero bug checks under Driver Verifier (standard settings) for the whole measurement run.
   3. Both prototypes load and run with memory integrity (HVCI) on, under test signing (section 5.2 question 4).
   4. Any `tcpip.sys` side effect (for example ICMP protocol-unreachable replies) can be suppressed by documented means.
2. **Performance (only if all gates pass).**
   1. At least 10 runs per arm and per packet size; packet sizes, run duration, GMTP stream and system settings are stated in advance and not changed between arms; VM CPUs pinned and the same virtual switch for both arms.
   2. The CPU measurement tool is named in the results before the first run.
   3. Report the median, the interquartile range, and a 95 percent bootstrap confidence interval of the ratio NDIS / (WSK plus WFP) for throughput and for CPU per packet.
   4. NDIS shows an advantage only if the **whole** interval clears the bar: throughput ratio lower bound at least 1.20, or CPU-per-packet ratio upper bound at most 0.80.
3. **Effort.** Report lines of code and entry points for both prototypes. An advantage that needs more than twice the WSK plus WFP code is reported, but it does not by itself open an implementation issue; it is escalated to Leandro for a decision.
4. **Functional gap.** A functional gap means failing any item of section 5.2 question 1: capturing GMTP frames from the Linux peer, injecting the answer, doing so without `tcpip.sys` interfering, or having its emissions understood and suppressible.
5. **Outcome.** If the gates pass, the whole interval clears the bar, and the effort rule does not block, a new NDIS implementation issue is opened. Otherwise W7 is recorded as "not pursued" with the measured data, and this record moves from provisional to accepted for W7.

### 5.5 Licensing of the spike code

1. `microsoft/Windows-driver-samples` (the source of `ndislwf` and `ndisprot`) is licensed MS-PL [R35]. The FSF licence list says of the Ms-PL: "it has a copyleft that is not strong, but incompatible with the GNU GPL" [R34].
2. Files derived from Microsoft samples keep their MS-PL notice and carry `SPDX-License-Identifier: MS-PL`.
3. No code from the GPL-2.0-only `gmtp/` tree is copied into Windows driver code. The Linux peer runs as a separate program in its own VM, which is fine.
4. The repository `LICENSE` at the inspected commit covers two classes only: Linux kernel code (GPL-2.0-only) and user-space code (AGPL-3.0-only). A Windows kernel driver under `os/windows/` is in neither. The spike therefore **does not merge to `main` until `LICENSE` names the `os/windows/` class**, following the outcome of [#92](https://github.com/leandromsales/gmtp/issues/92) and PR [#124](https://github.com/leandromsales/gmtp/pull/124).

## 6. Signing and cost constraints (W5, W6, W7)

1. **Signing is mandatory.** 64-bit Windows loads kernel-mode drivers only if the kernel can verify their signature [R21]. "Starting with Windows 10, version 1607, Windows will not load any new kernel-mode drivers which are not signed by the Dev Portal" [R23].
2. **An EV certificate is required to open the account, for attestation and production alike.** "Note that an EV code signing certificate is required to establish a dashboard account" [R23]. The attestation guide lists "You must have an extended validation (EV) code signing certificate" as a prerequisite and says "If your organization doesn't have a certificate, purchase an EV certificate" [R24].
3. **Production signing needs HLK logs.** "For production drivers, you should submit HLK/HCK test logs": for each Windows 10 version, "download the Windows HLK (Hardware Lab Kit) for that version and run a full cert pass against the client for that version. You'll get one log per version", merged and submitted to the dashboard; the WHCP policy of each target Windows version applies [R23][R27]. Besides the certificate, this is a recurring effort cost: an HLK lab and a test pass per Windows version.
4. **Attestation signing is for testing, on client systems.** "For testing on Windows 10 client only systems, you can submit your drivers for attestation signing, which does not require HLK testing" [R23]; "Attestation signed drivers that target retail audiences aren't published on Windows Update" [R24]. The pages read document attestation for Windows 10 **client** systems only and do not state that it covers Windows Server. A W6 relay is the typical Windows Server use case, so planning assumes the full HLK path for it **[assessment]**.
5. **Secure Boot.** The signature requirement stays in force with Secure Boot on; the documented exceptions to the Dev Portal requirement include "Secure Boot is off in the BIOS" [R23], which is a test condition, not a deployment plan.
6. **Cost forecast per route** (no price is stated because none was read from a Microsoft source; the certificate is a purchase from a third-party authority [R24]):

| Route | Recurring cost items | Notes |
| --- | --- | --- |
| W5 WSK protocol driver | EV certificate; Hardware Developer Program account; HLK lab and a WHCP run per Windows version for retail distribution; attestation only for client-system testing | Also needs W3 for `socket()` |
| W6 WFP callout driver (relay) | Same as W5; **full HLK path** because the relay target is Windows Server [assessment] | Only needed for a Windows relay. WinDivert (W11) could avoid GMTP's own driver for prototypes |
| W7 NDIS filter or protocol driver | Same as W5; an NDIS filter also ships an INF network service and needs per-adapter installation [R17] | Not pursued, so no spend is forecast unless the spike opens an implementation issue |

Under the program rules, nothing is bought, and no account or lab is created, without a cost forecast and Leandro's approval in his own words.

## 7. Summary of decisions

1. **Excluded:** W4 (LSP) and W8 (TDI), on Microsoft's own deprecation and support statements [R4][R5][R6][R10].
2. **Not pursued, provisional:** W7 (NDIS protocol or filter driver), pending the spike in section 5.
3. **Considered and not pursued or out of scope:** W12 (XDP for Windows), W13 (eBPF for Windows) and W14 (NetAdapterCx); **candidate helpers for prototypes:** W10 (Wintun) and W11 (WinDivert), pending licence and signing checks (section 3.1).
4. **Pursued:** W1 (product route), W2 (testing), W9 (demos), W3, W5 and W6 (on demand, with approval for signing costs).

## References

Microsoft Learn and Microsoft GitHub (opened 2026-12-02):

1. [R1] TCP/IP raw sockets: <https://learn.microsoft.com/en-us/windows/win32/winsock/tcp-ip-raw-sockets-2>
2. [R2] Transport service providers: <https://learn.microsoft.com/en-us/windows/win32/winsock/transport-service-providers-2>
3. [R3] `WSCInstallProvider` function: <https://learn.microsoft.com/en-us/windows/win32/api/ws2spi/nf-ws2spi-wscinstallprovider>
4. [R4] Categorizing layered service providers and apps: <https://learn.microsoft.com/en-us/windows/win32/winsock/categorizing-layered-service-providers-and-applications>
5. [R5] `WSK_TDI_BEHAVIOR`: <https://learn.microsoft.com/en-us/windows-hardware/drivers/network/wsk-tdi-behavior>
6. [R6] Introduction to Winsock Kernel: <https://learn.microsoft.com/en-us/windows-hardware/drivers/network/introduction-to-winsock-kernel>
7. [R7] Introduction to Windows Filtering Platform callout drivers: <https://learn.microsoft.com/en-us/windows-hardware/drivers/network/introduction-to-windows-filtering-platform-callout-drivers>
8. [R8] Windows Filtering Platform architecture overview: <https://learn.microsoft.com/en-us/windows-hardware/drivers/network/windows-filtering-platform-architecture-overview>
9. [R9] `FwpsInjectNetworkSendAsync0`: <https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/fwpsk/nf-fwpsk-fwpsinjectnetworksendasync0>
10. [R10] Transport Driver Interface (previous versions): <https://learn.microsoft.com/en-us/previous-versions/windows/hardware/network/ff565685(v=vs.85)>
11. [R11] Advanced settings configuration in WSL: <https://learn.microsoft.com/en-us/windows/wsl/wsl-config>
12. [R12] NDIS protocol drivers: <https://learn.microsoft.com/en-us/windows-hardware/drivers/network/ndis-protocol-drivers2>
13. [R13] NDIS filter drivers: <https://learn.microsoft.com/en-us/windows-hardware/drivers/network/ndis-filter-drivers>
14. [R14] Sending data from a filter driver: <https://learn.microsoft.com/en-us/windows-hardware/drivers/network/sending-data-from-a-filter-driver>
15. [R15] MsQuic, Platforms documentation: <https://raw.githubusercontent.com/microsoft/msquic/main/docs/Platforms.md>
16. [R16] CodeMachine, TDI overview (third party; describes TLNPI as undocumented): <https://codemachine.com/articles/tdi_overview.html>
17. [R17] NDIS filter driver installation: <https://learn.microsoft.com/en-us/windows-hardware/drivers/network/ndis-filter-driver-installation>
18. [R18] NDIS connection-less protocol sample (`ndisprot`): <https://github.com/microsoft/Windows-driver-samples/tree/main/network/ndis/ndisprot>
19. [R19] NDIS 6.0 filter driver sample (`ndislwf`): <https://github.com/microsoft/Windows-driver-samples/tree/main/network/ndis/filter>
20. [R20] Types of filter drivers (monitoring, modifying, mandatory): <https://learn.microsoft.com/en-us/windows-hardware/drivers/network/types-of-filter-drivers>
21. [R21] Test signing: <https://learn.microsoft.com/en-us/windows-hardware/drivers/install/test-signing>
22. [R22] Memory integrity and virtualization-based security: <https://learn.microsoft.com/en-us/windows-hardware/drivers/bringup/device-guard-and-credential-guard>
23. [R23] Driver signing policy: <https://learn.microsoft.com/en-us/windows-hardware/drivers/install/kernel-mode-code-signing-policy--windows-vista-and-later->
24. [R24] Attestation signing of Windows drivers: <https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/code-signing-attestation>
25. [R25] `PFN_WSK_SOCKET` (`WskSocket`), socket types including `SOCK_RAW`: <https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wsk/nc-wsk-pfn_wsk_socket>
26. [R26] The TESTSIGNING boot configuration option: <https://learn.microsoft.com/en-us/windows-hardware/drivers/install/the-testsigning-boot-configuration-option>
27. [R27] Windows Hardware Lab Kit (HLK): <https://learn.microsoft.com/en-us/windows-hardware/test/hlk/>

Other mechanisms and licences (W10 to W14 in section 3.1; spike licensing in section 5.5), opened 2026-12-02:

28. [R28] Wintun, README and licence section: <https://git.zx2c4.com/wintun/tree/README.md> (mirror: <https://github.com/WireGuard/wintun>; binaries: <https://www.wintun.net/>)
29. [R29] WinDivert, README, LICENSE and documentation (layer names and Administrator-privileges requirement): <https://raw.githubusercontent.com/basil00/WinDivert/master/README>, <https://raw.githubusercontent.com/basil00/WinDivert/master/LICENSE> and <https://raw.githubusercontent.com/basil00/WinDivert/master/doc/windivert.html>
30. [R30] XDP for Windows, architecture: <https://raw.githubusercontent.com/microsoft/xdp-for-windows/main/docs/architecture.md>
31. [R31] XDP for Windows, FAQ: <https://raw.githubusercontent.com/microsoft/xdp-for-windows/main/docs/faq.md>
32. [R32] eBPF for Windows, README: <https://github.com/microsoft/ebpf-for-windows>
33. [R33] Network Adapter WDF Class Extension (NetAdapterCx): <https://learn.microsoft.com/en-us/windows-hardware/drivers/netcx/>
34. [R34] GNU Project, Various licenses and comments about them (Ms-PL): <https://www.gnu.org/licenses/license-list.html>
35. [R35] Windows-driver-samples, LICENSE (MS-PL): <https://raw.githubusercontent.com/microsoft/Windows-driver-samples/main/LICENSE>
