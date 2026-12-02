# GMTP on <Platform> (<strategy>)

<!--
How to use this template
1. Copy it to docs/platforms/<os>.md (or <os>-<strategy>.md when one OS has several strategies, for example windows-wsk.md).
2. Keep every section heading. Write "Not applicable" with one sentence of reason instead of deleting a section.
3. Every command must have been run by the author on the stated versions. Paste real output, never invented output.
4. Every external fact needs a link in "References". Mark engineering judgement as [assessment].
5. Update the row of this platform in docs/platforms/README.md in the same PR.
Delete this comment block in the real document.
-->

| Field | Value |
| --- | --- |
| Status | Prototype / In progress / Planned / Study / Excluded (same as the support matrix) |
| Strategy | for example: user-space GMTP over UDP; kernel driver; vendor module |
| Code | `os/<os>/<strategy>/` and the shared parts it uses (`core/`, `hal/`, `transport/udp/`, `lib/libgmtp/`) |
| Tested versions | OS version and build, compiler and SDK versions, GMTP commit SHA |
| Licence | Licence of this port and of any third-party component it links |
| Issues | implementation issue, CI issue, demo issue, documentation issue |
| Last verified | YYYY-MM-DD (America/Maceio) by <who>, commit `<sha>` |

## 1. Architecture

What runs where (user space, kernel, service, driver), which OS extension point is used, and how it maps onto the HAL contract of the shared core (ADR from #60). Include a small diagram (Mermaid or ASCII). State which GMTP roles are supported: sender (server), receiver (client), relay (GMTP-Inter), and which are not.

## 2. Prerequisites

Hardware, OS edition, privileges (administrator, root, developer mode, test signing), toolchains, SDKs and their exact versions. Say clearly if anything costs money (certificates, developer programmes, paid runners); no such item is used without Leandro's written approval and a cost forecast.

## 3. Build

Exact commands from a clean checkout, with expected artefacts and their paths. Include the CI job that builds the same thing.

## 4. Install

How to install and how to verify the installation (version command, loaded module or service status). Package names and signing state.

## 5. Usage

Minimal sender and receiver example with the socket-like API or the platform API. Configuration knobs (sysctl, registry, Kconfig, environment variables) and their defaults.

## 6. GStreamer demo

How to run the platform's GStreamer demo (sender, receiver and, where supported, relay), with pipelines that were actually run and what the viewer should see. Link the demo issue.

## 7. Interoperability

Which other GMTP implementations this port was tested against (for example the Linux kernel module, the user-space library over UDP), in which direction, with which wire identity (IP protocol number or UDP encapsulation) and with which results.

## 8. Performance and limits

Measured numbers only, each with its test set-up and commit. Known functional gaps (IPv6, relay role, multicast, NAT), size limits, and platform restrictions (sandboxing, privileges, background execution).

## 9. Troubleshooting

Symptom, cause, fix. Include how to collect logs and traces on this platform.

## 10. Security

Attack surface added by this port (privileged components, listening ports, drivers), how it is signed, how updates are delivered, and how to report a vulnerability.

## 11. Uninstall

Commands that remove every installed component and restore the previous system state. How to verify that nothing is left behind.

## 12. References

Numbered list of every source cited above, with full URLs. Vendor documentation first, then standards (RFCs), then papers, then third-party articles.
