# Decision record: Windows extension mechanisms for GMTP (W1 to W9), NDIS evaluation and rejection of LSP and TDI

| Field | Value |
| --- | --- |
| Issue | [#81](https://github.com/leandromsales/gmtp/issues/81) (Windows strategy C4), part of [#58](https://github.com/leandromsales/gmtp/issues/58) |
| Status | **Accepted** for W4 (LSP) and W8 (TDI): excluded. **Provisional** for W7 (NDIS): not pursued, pending the time-boxed spike in section 5 |
| Date | 2026-12-02 (America/Maceio, UTC-3) |
| Author | GMTP-CRO, for Leandro Melo de Sales |
| Basis | GMTP-CRO OS support study, `cro/reports/os-support-study.md` in `leandromsales/bot-gmtp` at commit `a41f7b5` (sections 4.2 to 4.5), re-checked against Microsoft Learn on 2026-12-02 |
| GMTP code inspected | `leandromsales/gmtp` `main` at `1b37d38fa` |

All Microsoft Learn and GitHub pages listed in [References](#references) were opened on 2026-12-02. Quotations are copied from those pages. Statements marked **[assessment]** are engineering judgement, not measurements. No Windows experiment has been run for this record, and no money was spent.

## 1. Question

Leandro asked that no Windows mechanism be skipped silently. This record lists every mechanism considered in the study (W1 to W9), gives a decision for each with its evidence and the condition that would reopen it, evaluates the NDIS route (W7) against WSK plus WFP (W5 plus W6), and formally rejects the two deprecated mechanisms, Layered Service Providers (LSP, W4) and the Transport Driver Interface (TDI, W8).

## 2. What GMTP needs from an operating system

GMTP today is a Linux kernel transport (`gmtp/host/net/gmtp/ipv4.c`, `gmtp/common/net/gmtp/gmtp-inter/`):

1. a receive hook for its IP protocol number (`inet_add_protocol`, protocol 254 today, 100 planned in [#59](https://github.com/leandromsales/gmtp/issues/59));
2. a socket type for applications (`inet_register_protosw`, `SOCK_GMTP`);
3. on-path packet hooks for relays (GMTP-Inter, netfilter `PRE_ROUTING`, `LOCAL_IN`, `LOCAL_OUT`, `POST_ROUTING`).

On Windows, no documented interface lets a third party add a transport inside Microsoft's TCP/IP driver (`tcpip.sys`); the study found none, and a third-party article describes the interface between `afd.sys` and `tcpip.sys` as undocumented [R16]. Every option below therefore re-creates one or more of these three needs beside `tcpip.sys` or above it.

## 3. Decision table (W1 to W9)

| ID | Mechanism | Decision | Evidence | Revisit when |
| --- | --- | --- | --- | --- |
| W1 | User-mode library or service over UDP | **Pursue** (primary product route, [#76](https://github.com/leandromsales/gmtp/issues/76)) | Standard Winsock, no driver, no administrator rights. Same design as MsQuic, whose user-mode applications "use `msquic.dll`" while Windows itself ships `msquic.sys` [R15] | n/a (baseline) |
| W2 | User mode over raw IP sockets | **Pursue for testing and interoperability only** ([#77](https://github.com/leandromsales/gmtp/issues/77)) | Raw sockets can carry "an experimental protocol that is not directly supported by the Winsock service provider"; "only members of the Administrators group can create sockets of type SOCK_RAW"; "all applications listening for a specific protocol will receive all packets received for this protocol" and this "is also not suitable for high-performance applications" [R1] | Never as a product route while it needs administrator rights |
| W3 | Winsock 2 SPI base transport provider | **Pursue later** on top of W1, W2 or W5 ([#80](https://github.com/leandromsales/gmtp/issues/80)) | Transport providers are installed in the Winsock catalog with `WSCInstallProvider` [R2][R3]. Gives unmodified applications `socket(AF_INET, SOCK_GMTP, IPPROTO_GMTP)` | If Microsoft deprecates base providers, or if the modern app models cannot load them (not verified) |
| W4 | Layered Service Provider (LSP) | **Rejected** | "Layered Service Providers are deprecated. Starting with Windows 8 and Windows Server 2012, use Windows Filtering Platform." [R4]. An LSP also only layers over an existing base protocol, so it cannot introduce a new transport by itself [R4] | Not reopened. A Microsoft reversal of the deprecation would be required |
| W5 | Kernel protocol driver on Winsock Kernel (WSK) | **Pursue on demand** ([#78](https://github.com/leandromsales/gmtp/issues/78)) | Microsoft's raw-socket page says that to avoid raw-socket limits "it may be required to write a Windows network protocol driver" and that on Windows Vista and later WSK can be used for it [R1]. WSK is the kernel-mode socket interface that replaces TDI clients [R6] | Started only with a funded need and Leandro's approval of signing costs (section 6) |
| W6 | Windows Filtering Platform (WFP) callout driver | **Pursue on demand** for Windows relays ([#79](https://github.com/leandromsales/gmtp/issues/79)) | Callouts support "Deep Inspection", "Packet Modification" ("modification and reinjection of the network packet headers or data") [R7]; WFP has filtering layers "at key points in the TCP/IP stack" [R8]; `FwpsInjectNetworkSendAsync0` injects IP packets [R9] | Same as W5 |
| W7 | NDIS protocol or filter driver | **Not pursued (provisional)**; spike defined in section 5 | See section 4 | Spike result shows a clear advantage over W5 plus W6 (section 5.4) |
| W8 | TDI transport or TDI filter | **Rejected** | "TDI isn't supported in Microsoft Windows versions after Windows Vista. Use Windows Filtering Platform or Winsock Kernel instead." [R6]; "The TDI feature is deprecated and will be removed in future versions of Microsoft Windows." [R5][R10] | Not reopened |
| W9 | WSL 2 (Linux kernel in a managed VM) | **Pursue for demos** ([#82](https://github.com/leandromsales/gmtp/issues/82)) | `.wslconfig` accepts a custom `kernel` and networking modes including NAT and mirrored [R11]. Runs the existing Linux GMTP unchanged; it is not a native Windows implementation | Whether IP-protocol GMTP packets cross WSL networking is still **not verified**; #82 must test it |

## 4. Evaluation of NDIS (W7) against WSK plus WFP (W5 plus W6)

### 4.1 What NDIS offers

1. **Protocol drivers.** "A network protocol, which is the highest driver in the Network Driver Interface Specification (NDIS) hierarchy of drivers, is often used as the lowest-level driver in a transport driver that implements a transport protocol stack, such as a TCP/IP stack." At its upper edge "a transport protocol driver has a private interface to a higher-level driver" [R12].
2. **Filter drivers.** "NDIS 6.0 introduced NDIS filter drivers. Filter drivers can monitor and modify the interaction between protocol drivers and miniport drivers." [R13]. A modifying filter can originate traffic: "Filter drivers can initiate send requests or filter send requests that overlying drivers initiate", using `NdisFSendNetBufferLists` [R14]. Filters are installed per network service through an INF file and the `INetCfg` interfaces [R17].
3. **Samples.** Microsoft's connection-less protocol sample "supports sending and receiving raw Ethernet frames using `ReadFile`/`WriteFile` calls from user-mode. It only receives frames with a specific EtherType field" [R18]. The `ndislwf` filter sample is "a do-nothing pass-through NDIS 6 filter driver" that "could originate new packets to send or receive" [R19].

### 4.2 Consequences for GMTP

| Criterion | NDIS protocol or filter driver (W7) | WSK protocol driver plus WFP callouts (W5 plus W6) |
| --- | --- | --- |
| Layer the driver sees | Link-layer frames (`NET_BUFFER_LIST`s between protocol and miniport drivers) [R13][R14] | IP packets and sockets: WFP layers inside the TCP/IP stack [R8]; WSK sockets including raw IP [R6] |
| IP work GMTP must re-implement | Ethernet and VLAN parsing, IPv4 header validation and checksums, fragmentation and reassembly, routing and neighbour resolution for packets it originates **[assessment]** | None of the above: `tcpip.sys` keeps doing IP; GMTP handles only its own header **[assessment]** |
| Coexistence with `tcpip.sys` | A protocol driver binds by EtherType [R18]; GMTP over IPv4 shares EtherType 0x0800 with `tcpip.sys`, so both stacks see the same frames. How `tcpip.sys` reacts to an IP protocol it does not know (for example ICMP "protocol unreachable") is **not documented in the pages read** and must be measured | Sanctioned path for new protocol drivers [R1] and for packet interception [R4][R6] |
| Application interface | Private interface (IOCTL or `ReadFile`/`WriteFile`) [R12][R18]; `socket()` needs a W3 provider on top | Same: private interface or W3 provider |
| Relay role (GMTP-Inter) | Possible in a modifying filter, but the filter sees every frame on every bound adapter **[assessment]** | WFP is the documented counterpart of on-path hooks: inspection, modification, reinjection [R7][R9] |
| Installation and operations | INF network service, `INetCfg`, per-adapter bindings; a mandatory filter that fails to load tears down the adapter stack [R17][R20] | Driver service plus WFP filter registration; no per-adapter binding **[assessment]** |
| Signing and distribution | Same kernel-mode signing rules as any driver (section 6) | Same |
| Stability risk | A bug in a filter on the data path affects all traffic on the adapter, not only GMTP **[assessment]** | A bug in the callout affects traffic matched by its filters **[assessment]** |
| Performance | **Unknown** (no measurement) | **Unknown** (no measurement) |

### 4.3 Provisional conclusion

NDIS offers no capability GMTP needs that WSK plus WFP lacks, and it adds IP-layer work and operational risk **[assessment]**. The study reached the same view (W7: "more work than W5+W6 for no clear gain"). Because performance has not been measured, the decision is provisional and the spike in section 5 defines the evidence that would overturn it.

## 5. Time-boxed spike (defined, not yet run)

The issue asks for a feasibility spike. It cannot run yet: it needs a Windows VM with test signing and the WSK baseline from [#78](https://github.com/leandromsales/gmtp/issues/78), and the Windows test lab is tracked in [#85](https://github.com/leandromsales/gmtp/issues/85). The plan below is fixed now so that the result is decided by data, not preference.

### 5.1 Set-up (zero spend)

1. Windows VM with test signing enabled. Microsoft documents test signing and the temporary ways to disable load-time signature enforcement for development and testing [R21]; no certificate purchase is needed for this.
2. Build from the Microsoft samples: `ndislwf` modified to recognise IPv4 frames whose protocol field is the GMTP number [R19], and the WSK plus WFP prototype from #78 and #79 as the baseline.
3. Peer: the Linux kernel GMTP from this repository in a second VM on the same virtual switch.
4. Time box: 5 working days of GMTP-CTO effort, then stop and report, whatever the state.

### 5.2 Questions the spike must answer

1. Can a filter capture and inject GMTP frames (receive from the Linux peer, answer it) without `tcpip.sys` interfering, and what does `tcpip.sys` emit when it also sees those frames?
2. Lines of code and number of NDIS or WFP entry points each prototype needs for the same GMTP echo exchange.
3. Throughput and per-packet CPU cost for a fixed GMTP data stream at the same packet size, NDIS filter versus WSK plus WFP, with at least 10 runs each.
4. Behaviour with memory integrity (HVCI) enabled [R22], and with Driver Verifier on.

### 5.3 Outputs

1. Spike code under `os/windows/ndis/`, building in CI, as required by the issue.
2. A results section appended to this record with the raw numbers and the commit SHA.

### 5.4 Decision rule (proposed thresholds; GMTP-REV may adjust them before the spike runs)

NDIS becomes a candidate (and a new implementation issue is opened) only if the spike shows a clear advantage: at least 20 percent higher throughput or 20 percent lower CPU per packet than WSK plus WFP on the same set-up, with no functional gap and no `tcpip.sys` interference that cannot be suppressed. Otherwise W7 is recorded as "not pursued" with the measured data, and this record moves from provisional to accepted for W7.

## 6. Signing and cost constraints (W5, W6, W7)

Kernel-mode drivers must be signed to load on 64-bit Windows [R21][R23]. Attestation signing exists for testing, and attestation-signed drivers that target retail audiences are not published on Windows Update [R24]. Any production kernel route therefore implies a recurring certificate cost and a Partner Center identity. Under the program rules, nothing is bought without a cost forecast and Leandro's approval in his own words.

## 7. Summary of decisions

1. **Excluded:** W4 (LSP) and W8 (TDI), on Microsoft's own deprecation and support statements [R4][R5][R6][R10].
2. **Not pursued, provisional:** W7 (NDIS protocol or filter driver), pending the spike in section 5.
3. **Pursued:** W1 (product route), W2 (testing), W9 (demos), W3, W5 and W6 (on demand, with approval for signing costs).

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
15. [R15] MsQuic, Platforms documentation: <https://github.com/microsoft/msquic/blob/main/docs/Platforms.md>
16. [R16] CodeMachine, TDI overview (third party; describes TLNPI as undocumented): <https://codemachine.com/articles/tdi_overview.html>
17. [R17] NDIS filter driver installation: <https://learn.microsoft.com/en-us/windows-hardware/drivers/network/ndis-filter-driver-installation>
18. [R18] NDIS connection-less protocol sample (`ndisprot`): <https://github.com/microsoft/Windows-driver-samples/tree/main/network/ndis/ndisprot>
19. [R19] NDIS 6.0 filter driver sample (`ndislwf`): <https://github.com/microsoft/Windows-driver-samples/tree/main/network/ndis/filter>
20. [R20] Types of filter drivers (monitoring, modifying, mandatory): <https://learn.microsoft.com/en-us/windows-hardware/drivers/network/types-of-filter-drivers>
21. [R21] Test signing: <https://learn.microsoft.com/en-us/windows-hardware/drivers/install/test-signing>
22. [R22] Memory integrity and virtualization-based security: <https://learn.microsoft.com/en-us/windows-hardware/drivers/bringup/device-guard-and-credential-guard>
23. [R23] Driver signing policy: <https://learn.microsoft.com/en-us/windows-hardware/drivers/install/kernel-mode-code-signing-policy--windows-vista-and-later->
24. [R24] Attestation signing of Windows drivers: <https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/code-signing-attestation>
