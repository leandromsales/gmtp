# GMTP platform support matrix

This page is the single place that says which operating systems GMTP runs on, through which strategy, how mature each port is, and where its documentation lives. A short summary table, including how each port was tested, is in the root [README.md](https://github.com/leandromsales/gmtp/blob/main/README.md#platform-support). Every per-platform document under `docs/platforms/` starts from [`TEMPLATE.md`](TEMPLATE.md), and every new platform follows [`CONTRIBUTING.md`](CONTRIBUTING.md).

Program epic: [#58](https://github.com/leandromsales/gmtp/issues/58). Target repository layout and HAL contract: [#60](https://github.com/leandromsales/gmtp/issues/60) (ADR `docs/architecture/multi-os.md`, not merged yet; this page follows the layout proposed in the issue and will be updated when the ADR lands).

## Status legend

| Status | Meaning |
| --- | --- |
| **Prototype** | Code exists in this repository and has run in experiments, but there is no release, package or stability promise |
| **In progress** | An implementation PR is open or code is partly merged |
| **Planned** | An issue exists; no code yet |
| **Study** | Feasibility or decision work; the outcome may be "not pursued" |
| **Excluded** | Evaluated and rejected, with a decision record |

Only the maintainers change a row's status, and only with a link to the merged PR, test run or decision record that justifies it. A row never claims more than its evidence.

## Matrix

Licence column: the repository today is GPL-2.0-only for kernel code and AGPL-3.0-only for user-space code (see [`LICENSE`](https://raw.githubusercontent.com/leandromsales/gmtp/main/LICENSE)). The licence of the future shared `core/` and `lib/` is an open decision ([#92](https://github.com/leandromsales/gmtp/issues/92), [#60](https://github.com/leandromsales/gmtp/issues/60)); until it is taken, new shared code defaults to GPL-2.0-only.

Wire identity column: GMTP uses the IANA-assigned IP protocol number 100 by default since [#59](https://github.com/leandromsales/gmtp/issues/59) (see [IANA protocol number 100](../iana-protocol-100.md)); the number 254, which [RFC 3692](https://www.rfc-editor.org/rfc/rfc3692) reserves for experiments, stays available as the `GMTP_IPPROTO_EXPERIMENTAL` compatibility build option; and [#62](https://github.com/leandromsales/gmtp/issues/62) specifies GMTP over UDP.

### Linux

| Platform | Strategy | Code (planned path) | Status | Licence / limits | How to install | Issues | Docs |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Linux host kernel (net-next 7.3) | In-kernel transport, `socket(AF_INET, SOCK_GMTP, IPPROTO_GMTP)`, netfilter relays (GMTP-Inter) | `gmtp/` today, `os/linux/kernel/` after migration | **Prototype** | GPL-2.0-only. IPv4 only. Needs a patched kernel (`linux/patches/`) | Build the kernel as in the root [`README.md`](https://raw.githubusercontent.com/leandromsales/gmtp/main/README.md) | [#71](https://github.com/leandromsales/gmtp/issues/71) | [#75](https://github.com/leandromsales/gmtp/issues/75) |
| Linux NUSE / ns-3 DCE library | Same kernel code linked into `liblinux.so` for simulation | `gmtp/ns3/`, `app/ns-3-dce/` | **Prototype** | GPL-2.0-only (kernel), AGPL-3.0-only (scenarios). Simulation only | [`docs/setup-instructions/`](https://raw.githubusercontent.com/leandromsales/gmtp/main/docs/setup-instructions/README.md) | [#71](https://github.com/leandromsales/gmtp/issues/71) | [#75](https://github.com/leandromsales/gmtp/issues/75) |
| Linux PREEMPT_RT | Same kernel code built with `CONFIG_PREEMPT_RT` | `os/linux/rt/` (config fragments, scripts) | **Planned** | Validation only: no RT claim until the lockdep and latency runs pass | Not yet | [#73](https://github.com/leandromsales/gmtp/issues/73) | [#75](https://github.com/leandromsales/gmtp/issues/75) (`linux-rt.md`) |
| Linux user space | GMTP over UDP through `libgmtp` | `lib/libgmtp/` | **Prototype** | GPL-2.0-only (pending #92). IPv4 required; IPv6 and multicast skipped when the host cannot bind them | CMake or Meson, see [`libgmtp.md`](libgmtp.md) | [#64](https://github.com/leandromsales/gmtp/issues/64), [#72](https://github.com/leandromsales/gmtp/issues/72) | [`libgmtp.md`](libgmtp.md) |
| Linux user space, relay | Portable `relayd` (unicast fan-out, optional multicast, `/metrics`, optional IP-100 gateway) | `relayd/`, `os/linux/userspace/` | **Prototype** | GPL-2.0-only (pending #92). Gateway needs `CAP_NET_RAW` and is compiled only on Linux | CMake, see [`relayd.md`](relayd.md) | [#65](https://github.com/leandromsales/gmtp/issues/65) | [`relayd.md`](relayd.md) |
| GStreamer plugin | `gst-plugin-gmtp`: Linux kernel `SOCK_GMTP` and/or portable `libgmtp` (GMTP-over-UDP), selected by the `transport` property | `app/gstreamer/gst-plugin-gmtp/` | **Prototype** | AGPL-3.0-only (plugin); statically links GPL-2.0-only `libgmtp` (pending #92) | Meson or Autotools, see [`gstreamer.md`](gstreamer.md) | [#66](https://github.com/leandromsales/gmtp/issues/66), [#19](https://github.com/leandromsales/gmtp/issues/19) | [`gstreamer.md`](gstreamer.md) |

### Windows

| Platform | Strategy | Code (planned path) | Status | Licence / limits | How to install | Issues | Docs |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Windows, strategy A | User-space GMTP over UDP (`libgmtp` Winsock2 backend) and portable `relayd` (WinSW sample; native service still #76) | `lib/libgmtp/`, `relayd/`, `os/windows/userspace/` | **Prototype** | No driver, no administrator rights. GPL-2.0-only (pending #92) | CMake, see [`libgmtp.md`](libgmtp.md) and [`relayd.md`](relayd.md) | [#64](https://github.com/leandromsales/gmtp/issues/64), [#65](https://github.com/leandromsales/gmtp/issues/65), [#76](https://github.com/leandromsales/gmtp/issues/76) | [`libgmtp.md`](libgmtp.md), [`relayd.md`](relayd.md), [#84](https://github.com/leandromsales/gmtp/issues/84) |
| Windows, strategy B | User-mode GMTP over raw IP | `os/windows/rawip/` | **Planned** | Administrators only (Winsock raw sockets, [Microsoft Learn](https://learn.microsoft.com/en-us/windows/win32/winsock/tcp-ip-raw-sockets-2)); interoperability and testing, not products | Not yet | [#77](https://github.com/leandromsales/gmtp/issues/77) | [#84](https://github.com/leandromsales/gmtp/issues/84) |
| Windows, strategy C1 | Kernel protocol driver on Winsock Kernel (WSK) | `os/windows/driver-wsk/` | **Planned** | Signing needs an EV code signing certificate, which Microsoft says to purchase if the organisation has none ([attestation prerequisites](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/code-signing-attestation)); production signing also needs HLK test logs; spend needs Leandro's approval | Not yet | [#78](https://github.com/leandromsales/gmtp/issues/78) | [#84](https://github.com/leandromsales/gmtp/issues/84) |
| Windows, strategy C2 | WFP callout driver for relays | `os/windows/wfp/` | **Planned** | Same signing constraints as C1 | Not yet | [#79](https://github.com/leandromsales/gmtp/issues/79) | [#84](https://github.com/leandromsales/gmtp/issues/84) |
| Windows, strategy C3 | Winsock 2 SPI base transport provider | `os/windows/winsock-provider/` | **Planned** | Installation needs administrator rights | Not yet | [#80](https://github.com/leandromsales/gmtp/issues/80) | [#84](https://github.com/leandromsales/gmtp/issues/84) |
| Windows, strategy C4 | NDIS protocol or filter driver | `os/windows/ndis/` | **Study** | NDIS is being evaluated against WSK + WFP; the decision record is in PR [#126](https://github.com/leandromsales/gmtp/pull/126), linked here when merged. Microsoft: [NDIS filter drivers](https://learn.microsoft.com/en-us/windows-hardware/drivers/network/ndis-filter-drivers) | n/a | [#81](https://github.com/leandromsales/gmtp/issues/81) | [#84](https://github.com/leandromsales/gmtp/issues/84) |
| Windows, WSL 2 | Linux GMTP inside the WSL 2 VM | `os/windows/wsl2/` | **Planned** | Not a native Windows implementation | Not yet | [#82](https://github.com/leandromsales/gmtp/issues/82) | [#84](https://github.com/leandromsales/gmtp/issues/84) |
| Windows LSP, TDI | Layered Service Provider; TDI transport | none | **Excluded** | Microsoft Learn: ["Layered Service Providers are deprecated. Starting with Windows 8 and Windows Server 2012, use Windows Filtering Platform"](https://learn.microsoft.com/en-us/windows/win32/winsock/categorizing-layered-service-providers-and-applications); ["TDI isn't supported in Microsoft Windows versions after Windows Vista"](https://learn.microsoft.com/en-us/windows-hardware/drivers/network/introduction-to-winsock-kernel). Decision record: PR [#126](https://github.com/leandromsales/gmtp/pull/126), linked here when merged | n/a | [#81](https://github.com/leandromsales/gmtp/issues/81) | n/a |

### Mobile, Apple and BSD

| Platform | Strategy | Code (planned path) | Status | Licence / limits | How to install | Issues | Docs |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Android (apps) | NDK user-space GMTP over UDP, JNI bindings, AAR | `os/android/ndk/`, `os/android/jni/` | **Planned** | Licence pending #92 | Not yet | [#86](https://github.com/leandromsales/gmtp/issues/86) | [#89](https://github.com/leandromsales/gmtp/issues/89) |
| Android (kernel) | Vendor module through the GKI KMI | `os/android/gki/` | **Study** | Depends on GKI symbol lists and OEM cooperation | n/a | [#87](https://github.com/leandromsales/gmtp/issues/87) | [#89](https://github.com/leandromsales/gmtp/issues/89) |
| macOS, iOS, iPadOS, tvOS | POSIX `libgmtp` and `relayd` on macOS CI; XCFramework and Network.framework (`NWProtocolFramer`) still #91 | `lib/libgmtp/`, `relayd/`, `os/apple/userspace/`, `os/apple/xcframework/`, `os/apple/networkframework/` | **Prototype** (POSIX library and relayd); XCFramework **Planned** | App Store and GPL compatibility under study (#92) | CMake, see [`libgmtp.md`](libgmtp.md) and [`relayd.md`](relayd.md) | [#64](https://github.com/leandromsales/gmtp/issues/64), [#65](https://github.com/leandromsales/gmtp/issues/65), [#91](https://github.com/leandromsales/gmtp/issues/91) | [`libgmtp.md`](libgmtp.md), [`relayd.md`](relayd.md), [#94](https://github.com/leandromsales/gmtp/issues/94) |
| FreeBSD user space | `libgmtp` (POSIX backend) and portable `relayd` | `lib/libgmtp/`, `relayd/`, `os/freebsd/userspace/` | **Prototype** | GPL-2.0-only (pending #92) | CMake, see [`libgmtp.md`](libgmtp.md) and [`relayd.md`](relayd.md) | [#64](https://github.com/leandromsales/gmtp/issues/64), [#65](https://github.com/leandromsales/gmtp/issues/65), [#96](https://github.com/leandromsales/gmtp/issues/96) | [`libgmtp.md`](libgmtp.md), [`relayd.md`](relayd.md), [#100](https://github.com/leandromsales/gmtp/issues/100) |
| FreeBSD kernel | KLD through `protosw_register()` / `domain(9)`, relays through `pfil(9)` | `os/freebsd/kmod/`, `os/freebsd/pfil/` | **Planned** | FreeBSD policy keeps GPL code out of the static GENERIC kernel and allows it in pre-compiled modules ([licence guide](https://docs.freebsd.org/en/articles/license-guide/)); that policy governs the FreeBSD source tree, so an out-of-tree KLD is not covered by it **[assessment]** | Not yet | [#97](https://github.com/leandromsales/gmtp/issues/97), [#98](https://github.com/leandromsales/gmtp/issues/98) | [#100](https://github.com/leandromsales/gmtp/issues/100) |

### Embedded and RTOS

| Platform | Strategy | Code (planned path) | Status | Licence / limits | How to install | Issues | Docs |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Zephyr | Module with a registered socket backend | `os/zephyr/module/` | **Planned** | Out-of-tree module (Zephyr is Apache-2.0, [LICENSE](https://raw.githubusercontent.com/zephyrproject-rtos/zephyr/main/LICENSE)) | Not yet | [#102](https://github.com/leandromsales/gmtp/issues/102) | [#104](https://github.com/leandromsales/gmtp/issues/104) |
| Apache NuttX | usrsock daemon, then native port | `os/embedded/nuttx/` | **Planned** | Out-of-tree (NuttX is Apache-2.0, [LICENSE](https://raw.githubusercontent.com/apache/nuttx/master/LICENSE)) | Not yet | [#106](https://github.com/leandromsales/gmtp/issues/106) | [#111](https://github.com/leandromsales/gmtp/issues/111) |
| RIOT | GNRC network-protocol module | `os/embedded/riot/` | **Planned** | Out-of-tree (RIOT is LGPL-2.1, [LICENSE](https://raw.githubusercontent.com/riot-os/RIOT/master/LICENSE)) | Not yet | [#107](https://github.com/leandromsales/gmtp/issues/107) | [#111](https://github.com/leandromsales/gmtp/issues/111) |
| lwIP | RAW API (IP protocol) and UDP | `os/embedded/lwip/` | **Planned** | Out-of-tree (lwIP uses a BSD-style licence, [COPYING](https://raw.githubusercontent.com/lwip-tcpip/lwip/master/COPYING)) | Not yet | [#108](https://github.com/leandromsales/gmtp/issues/108) | [#111](https://github.com/leandromsales/gmtp/issues/111) |
| FreeRTOS+TCP | GMTP over UDP; raw-IP patch evaluated | `os/embedded/freertos-tcp/` | **Planned** | Out-of-tree (FreeRTOS+TCP is MIT, [LICENSE.md](https://raw.githubusercontent.com/FreeRTOS/FreeRTOS-Plus-TCP/main/LICENSE.md)) | Not yet | [#109](https://github.com/leandromsales/gmtp/issues/109) | [#111](https://github.com/leandromsales/gmtp/issues/111) |

### Browser

| Platform | Strategy | Code (planned path) | Status | Licence / limits | How to install | Issues | Docs |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Web browsers | WASM core plus an edge gateway (WebTransport, WebRTC DataChannel, WebSocket) or Direct Sockets in Isolated Web Apps | [`app/web/`](https://github.com/leandromsales/gmtp/tree/main/app/web) (reference codec, gateway core, four transports, examples and tests; merged in PR [#122](https://github.com/leandromsales/gmtp/pull/122)) | **In progress** | Browsers cannot open raw IP or arbitrary UDP sockets from ordinary pages. The WASM core ([#115](https://github.com/leandromsales/gmtp/issues/115)) and the gateways ([#116](https://github.com/leandromsales/gmtp/issues/116) to [#118](https://github.com/leandromsales/gmtp/issues/118)) are still open | Not yet | [#114](https://github.com/leandromsales/gmtp/issues/114) to [#121](https://github.com/leandromsales/gmtp/issues/121) | [`web-browser-gmtp.md`](../web-browser-gmtp.md) (architecture); the final browser guide is part of [#121](https://github.com/leandromsales/gmtp/issues/121) |

External facts in this table link to their primary source. Where a link is missing or the claim was not re-read, the cell says **[assessment]**. GitHub licence pages may return HTTP 503 to unauthenticated link checkers; the licence of each project was also confirmed through the GitHub licence API on 2026-12-02.

## How this page stays correct

1. A PR that adds, removes or changes the maturity of a port updates its row in the same PR.
2. "How to install" links to the platform document (made from [`TEMPLATE.md`](TEMPLATE.md)) as soon as one exists; "Not yet" means there is nothing a user can install.
3. The documentation site build and the link checker run in CI on every change under `docs/` (workflow `.github/workflows/docs.yml`). A broken internal or external link fails the check.
4. The website ([#113](https://github.com/leandromsales/gmtp/issues/113), gmtp.leandro.world) publishes the built site; publishing is wired up in that issue, not here.
