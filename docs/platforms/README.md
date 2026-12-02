# GMTP platform support matrix

This page is the single place that says which operating systems GMTP runs on, through which strategy, how mature each port is, and where its documentation lives. Every per-platform document under `docs/platforms/` starts from [`TEMPLATE.md`](TEMPLATE.md), and every new platform follows [`CONTRIBUTING.md`](CONTRIBUTING.md).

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

Licence column: the repository today is GPL-2.0-only for kernel code and AGPL-3.0-only for user-space code (see [`LICENSE`](https://github.com/leandromsales/gmtp/blob/main/LICENSE)). The licence of the future shared `core/` and `lib/` is an open decision ([#92](https://github.com/leandromsales/gmtp/issues/92), [#60](https://github.com/leandromsales/gmtp/issues/60)); until it is taken, new shared code defaults to GPL-2.0-only.

Wire identity column: GMTP currently uses IP protocol number 254, which RFC 3692 reserves for experiments; [#59](https://github.com/leandromsales/gmtp/issues/59) tracks the move to IANA number 100, and [#62](https://github.com/leandromsales/gmtp/issues/62) specifies GMTP over UDP.

### Linux

| Platform | Strategy | Code (planned path) | Status | Licence / limits | How to install | Issues | Docs |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Linux host kernel (net-next 7.3) | In-kernel transport, `socket(AF_INET, SOCK_GMTP, IPPROTO_GMTP)`, netfilter relays (GMTP-Inter) | `gmtp/` today, `os/linux/kernel/` after migration | **Prototype** | GPL-2.0-only. IPv4 only. Needs a patched kernel (`linux/patches/`) | Build the kernel as in the root [`README.md`](https://github.com/leandromsales/gmtp/blob/main/README.md) | [#71](https://github.com/leandromsales/gmtp/issues/71) | [#75](https://github.com/leandromsales/gmtp/issues/75) |
| Linux NUSE / ns-3 DCE library | Same kernel code linked into `liblinux.so` for simulation | `gmtp/ns3/`, `app/ns-3-dce/` | **Prototype** | GPL-2.0-only (kernel), AGPL-3.0-only (scenarios). Simulation only | [`docs/setup-instructions/`](https://github.com/leandromsales/gmtp/blob/main/docs/setup-instructions/README.md) | [#71](https://github.com/leandromsales/gmtp/issues/71) | [#75](https://github.com/leandromsales/gmtp/issues/75) |
| Linux PREEMPT_RT | Same kernel code built with `CONFIG_PREEMPT_RT` | `os/linux/rt/` (config fragments, scripts) | **Planned** (validation) | No RT claim until lockdep and latency runs pass | Not yet | [#73](https://github.com/leandromsales/gmtp/issues/73) | [#75](https://github.com/leandromsales/gmtp/issues/75) (`linux-rt.md`) |
| Linux user space | GMTP over UDP through `libgmtp` | `lib/libgmtp/`, `os/linux/userspace/` | **Planned** | Licence pending #92 | Not yet | [#72](https://github.com/leandromsales/gmtp/issues/72), [#64](https://github.com/leandromsales/gmtp/issues/64) | [#75](https://github.com/leandromsales/gmtp/issues/75) |

### Windows

| Platform | Strategy | Code (planned path) | Status | Licence / limits | How to install | Issues | Docs |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Windows, strategy A | User-space GMTP over UDP (library and Windows service) | `os/windows/userspace/` | **Planned** | No driver, no administrator rights | Not yet | [#76](https://github.com/leandromsales/gmtp/issues/76) | [#84](https://github.com/leandromsales/gmtp/issues/84) |
| Windows, strategy B | User-mode GMTP over raw IP | `os/windows/rawip/` | **Planned** | Administrators only (Winsock raw sockets); interoperability and testing, not products | Not yet | [#77](https://github.com/leandromsales/gmtp/issues/77) | [#84](https://github.com/leandromsales/gmtp/issues/84) |
| Windows, strategy C1 | Kernel protocol driver on Winsock Kernel (WSK) | `os/windows/driver-wsk/` | **Planned** | Production signing needs a paid EV certificate; spend needs Leandro's approval | Not yet | [#78](https://github.com/leandromsales/gmtp/issues/78) | [#84](https://github.com/leandromsales/gmtp/issues/84) |
| Windows, strategy C2 | WFP callout driver for relays | `os/windows/wfp/` | **Planned** | Same signing constraints as C1 | Not yet | [#79](https://github.com/leandromsales/gmtp/issues/79) | [#84](https://github.com/leandromsales/gmtp/issues/84) |
| Windows, strategy C3 | Winsock 2 SPI base transport provider | `os/windows/winsock-provider/` | **Planned** | Installation needs administrator rights | Not yet | [#80](https://github.com/leandromsales/gmtp/issues/80) | [#84](https://github.com/leandromsales/gmtp/issues/84) |
| Windows, strategy C4 | NDIS protocol or filter driver | `os/windows/ndis/` | **Study** | See the decision record from #81 | n/a | [#81](https://github.com/leandromsales/gmtp/issues/81) | [#84](https://github.com/leandromsales/gmtp/issues/84) |
| Windows, WSL 2 | Linux GMTP inside the WSL 2 VM | `os/windows/wsl2/` | **Planned** | Not a native Windows implementation | Not yet | [#82](https://github.com/leandromsales/gmtp/issues/82) | [#84](https://github.com/leandromsales/gmtp/issues/84) |
| Windows LSP, TDI | Layered Service Provider; TDI transport | none | **Excluded** | LSP deprecated since Windows 8; TDI not supported after Windows Vista (decision record from #81) | n/a | [#81](https://github.com/leandromsales/gmtp/issues/81) | n/a |

### Mobile, Apple and BSD

| Platform | Strategy | Code (planned path) | Status | Licence / limits | How to install | Issues | Docs |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Android (apps) | NDK user-space GMTP over UDP, JNI bindings, AAR | `os/android/ndk/`, `os/android/jni/` | **Planned** | Licence pending #92 | Not yet | [#86](https://github.com/leandromsales/gmtp/issues/86) | [#89](https://github.com/leandromsales/gmtp/issues/89) |
| Android (kernel) | Vendor module through the GKI KMI | `os/android/gki/` | **Study** | Depends on GKI symbol lists and OEM cooperation | n/a | [#87](https://github.com/leandromsales/gmtp/issues/87) | [#89](https://github.com/leandromsales/gmtp/issues/89) |
| macOS, iOS, iPadOS, tvOS | `libgmtp` XCFramework and Network.framework (`NWProtocolFramer`) over UDP | `os/apple/` | **Planned** | App Store and GPL compatibility under study (#92) | Not yet | [#91](https://github.com/leandromsales/gmtp/issues/91) | [#94](https://github.com/leandromsales/gmtp/issues/94) |
| FreeBSD user space | `libgmtp` and relay daemon | `os/freebsd/userspace/` | **Planned** | Licence pending #92 | Not yet | [#96](https://github.com/leandromsales/gmtp/issues/96) | [#100](https://github.com/leandromsales/gmtp/issues/100) |
| FreeBSD kernel | KLD through `protosw_register()` / `domain(9)`, relays through `pfil(9)` | `os/freebsd/kmod/`, `os/freebsd/pfil/` | **Planned** | GPL code allowed only as a loadable module, not in GENERIC | Not yet | [#97](https://github.com/leandromsales/gmtp/issues/97), [#98](https://github.com/leandromsales/gmtp/issues/98) | [#100](https://github.com/leandromsales/gmtp/issues/100) |

### Embedded and RTOS

| Platform | Strategy | Code (planned path) | Status | Licence / limits | How to install | Issues | Docs |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Zephyr | Module with a registered socket backend | `os/zephyr/` | **Planned** | Out-of-tree module (Zephyr is Apache-2.0) | Not yet | [#102](https://github.com/leandromsales/gmtp/issues/102) | [#104](https://github.com/leandromsales/gmtp/issues/104) |
| Apache NuttX | usrsock daemon, then native port | `os/embedded/nuttx/` | **Planned** | Out-of-tree (NuttX is Apache-2.0) | Not yet | [#106](https://github.com/leandromsales/gmtp/issues/106) | [#111](https://github.com/leandromsales/gmtp/issues/111) |
| RIOT | GNRC network-protocol module | `os/embedded/riot/` | **Planned** | Out-of-tree (RIOT is LGPL-2.1) | Not yet | [#107](https://github.com/leandromsales/gmtp/issues/107) | [#111](https://github.com/leandromsales/gmtp/issues/111) |
| lwIP | RAW API (IP protocol) and UDP | `os/embedded/lwip/` | **Planned** | Out-of-tree (lwIP uses a BSD-style licence) | Not yet | [#108](https://github.com/leandromsales/gmtp/issues/108) | [#111](https://github.com/leandromsales/gmtp/issues/111) |
| FreeRTOS+TCP | GMTP over UDP; raw-IP patch evaluated | `os/embedded/freertos-tcp/` | **Planned** | Out-of-tree (FreeRTOS+TCP is MIT) | Not yet | [#109](https://github.com/leandromsales/gmtp/issues/109) | [#111](https://github.com/leandromsales/gmtp/issues/111) |

### Browser

| Platform | Strategy | Code (planned path) | Status | Licence / limits | How to install | Issues | Docs |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Web browsers | WASM core plus an edge gateway (WebTransport, WebRTC DataChannel, WebSocket) or Direct Sockets in Isolated Web Apps | to be defined in #114 | **Planned** | Browsers cannot open raw IP or arbitrary UDP sockets from ordinary pages | Not yet | [#114](https://github.com/leandromsales/gmtp/issues/114) to [#121](https://github.com/leandromsales/gmtp/issues/121) | [#121](https://github.com/leandromsales/gmtp/issues/121) |

## How this page stays correct

1. A PR that adds, removes or changes the maturity of a port updates its row in the same PR.
2. "How to install" links to the platform document (made from [`TEMPLATE.md`](TEMPLATE.md)) as soon as one exists; "Not yet" means there is nothing a user can install.
3. The documentation site build and the link checker run in CI on every change under `docs/` (workflow `.github/workflows/docs.yml`). A broken internal or external link fails the check.
4. The website ([#113](https://github.com/leandromsales/gmtp/issues/113), gmtp.leandro.world) publishes the built site; publishing is wired up in that issue, not here.
