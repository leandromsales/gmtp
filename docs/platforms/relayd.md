# GMTP relayd (portable user-space relay and gateway)

| Field | Value |
| --- | --- |
| Status | Prototype |
| Strategy | User-space GMTP-over-UDP Profile 1 relay (`core/relay` + `libgmtp` + `transport/udp`), with an optional Linux raw-IP gateway for protocol 100 (and 254 when requested) |
| Code | `relayd/`, `os/linux/userspace/`, `os/windows/userspace/`, `os/apple/userspace/`, `os/freebsd/userspace/` |
| Tested versions | CI matrix of #68: Linux (GCC, Clang, ASan/UBSan, TSan), Windows MSVC and clang-cl, macOS 15 arm64, FreeBSD 14.2. The 3-node UDP topology and `/metrics` tests run on every hosted runner. |
| Licence | GPL-2.0-only until [#92](https://github.com/leandromsales/gmtp/issues/92) is decided |
| Issues | [#65](https://github.com/leandromsales/gmtp/issues/65) (this port), [#64](https://github.com/leandromsales/gmtp/issues/64) (`libgmtp`), [#62](https://github.com/leandromsales/gmtp/issues/62) (wire), [#76](https://github.com/leandromsales/gmtp/issues/76) (native Windows service) |
| Last verified | 2026-12-02 (America/Maceio) by GMTP-CTO on the `feat/portable-relayd` branch that closes #65 |

## 1. Architecture

`gmtp-relayd` is a hosted C11 daemon. It binds one UDP socket for GMTP-over-UDP Profile 1 and an optional loopback HTTP socket for metrics. Shared decision logic (flow table, client table, reporter election) lives in `core/relay/` and is the same code the Linux kernel port will use after #71. Packet I/O uses the portable backends in `relayd/backends/{posix,winsock}/`. Linux-only raw IP sockets for the gateway live in `os/linux/userspace/gateway_rawip.c` and are compiled out elsewhere.

Roles:

- **Relay (GMTP-Inter):** answers `REQUEST` with `REQUESTNOTIFY`, accepts `REGISTER` / `REGISTER_REPLY` / `ROUTE_NOTIFY` / `ELECT_REQUEST`, fans `DATA` out to every joined receiver (unicast by default, optional IPv4/IPv6 multicast egress), and tears the flow down on `CLOSE` / `RESET` or process shutdown.
- **Gateway:** on Linux, optionally bridges native GMTP on IP protocol 100 (and 254 if configured) to GMTP-over-UDP, rewriting version 0 to 1 and attaching an `ORIGIN` option (spec section 9).
- Sender and receiver roles stay in `libgmtp` or the kernel module; `relayd` is the middle box.

```
sender (libgmtp or native IP 100)
        |  one trunk copy
        v
   gmtp-relayd  ---- HTTP /metrics (OpenMetrics + JSON)
        |  fan-out
        +----> receiver A (libgmtp)
        +----> receiver B (libgmtp)
```

## 2. Prerequisites

A C11 toolchain (GCC, Clang, or MSVC) and CMake 3.16 or newer. No extra libraries. The daemon listens on a UDP port and, by default, on a loopback TCP port for metrics. The Linux gateway needs `CAP_NET_RAW` (or root) to open `SOCK_RAW` for protocol 100; without it, `relayd` logs a warning and stays UDP-only. Nothing here costs money: no certificates, paid runners or cloud accounts.

## 3. Build

From a clean checkout, the same commands as the `tests-linux` CI job:

```sh
cmake -S tests -B out/tests
cmake --build out/tests
ctest --test-dir out/tests --output-on-failure -R relayd
```

Artefacts: `out/tests/gmtp-relayd` (or `out/tests/Release/gmtp-relayd.exe` on Windows) and `out/tests/test_relayd`. Standalone: `cmake -S relayd -B out/relayd && cmake --build out/relayd`. CI jobs that build this: `tests-linux`, `tests-windows`, `tests-macos`, `tests-freebsd`, `tests-cross`, and the Android NDK compile-only job.

## 4. Install

Copy `gmtp-relayd` to `/usr/local/sbin/` (or a directory on `PATH`), the sample config from `relayd/conf/relayd.conf.sample` to `/etc/gmtp/relayd.conf`, and the matching service unit:

- Linux: `os/linux/userspace/gmtp-relayd.service` to `/etc/systemd/system/`
- macOS: `os/apple/userspace/com.gmtp.relayd.plist` to `/Library/LaunchDaemons/`
- FreeBSD: `os/freebsd/userspace/gmtp-relayd` to `/usr/local/etc/rc.d/`
- Windows: `os/windows/userspace/gmtp-relayd.xml` is a [WinSW](https://github.com/winsw/winsw) sample; a native service is #76

Verify with `gmtp-relayd --version`, which prints `gmtp-relayd 0.1.0`. No package or signature is produced yet (prototype).

## 5. Usage

```sh
gmtp-relayd -c /etc/gmtp/relayd.conf
# or, for a lab run:
gmtp-relayd --listen 127.0.0.1:61230 --metrics 127.0.0.1:9100
```

Two `libgmtp` receivers connect to the relay; a sender then connects to the same port and `gmtp_send`s a payload. Both receivers get a copy. `CLOSE` from the trunk, or a SIGINT / Ctrl+C, tears the flow down.

Important knobs (see `relayd/conf/relayd.conf.sample`):

| Key | Default | Meaning |
| --- | --- | --- |
| `listen` | `0.0.0.0:61230` in the sample; `127.0.0.1:61230` in the built-in default | UDP bind |
| `metrics` | `127.0.0.1:9100` in the sample | HTTP bind (loopback) |
| `gateway` | `off` | `100` or `100,254` (Linux only; 254 is off by default) |
| `unicast` | `on` | Unicast tree; `off` plus `mcast-egress` enables multicast |
| `allow-peer`, `allow-target`, `allow-flow` | empty (allow all) | Lab allow-lists; a non-empty list is restrictive |
| `upstream` | unset | Used when a `REQUEST` has no `TARGET` option |

## 6. GStreamer demo

Not applicable yet. The portable GStreamer plugin is [#66](https://github.com/leandromsales/gmtp/issues/66). Today's demo pipelines still use the in-tree Linux kernel plugin (`app/gstreamer/`).

## 7. Interoperability

- **libgmtp over UDP, both directions, IPv4 loopback:** the `relayd.topology` CTest (sender, relayd, two receivers) runs on Linux, Windows, macOS and FreeBSD 14 in the #68 matrix.
- **Native GMTP (IP 100) to UDP:** `relayd.gateway` checks the Section 9 translation (version 0 to 1, `ORIGIN`, shim checksum). `relayd.inject` injects a native inner `DATA` packet into a running daemon and checks that a UDP receiver gets the payload. A live `SOCK_RAW` loopback requires `CAP_NET_RAW` and is skipped when the socket cannot be opened; a kernel-module sender in QEMU remains available through the existing interop job when the module is loaded.

## 8. Performance and limits

No production-load measurement is claimed in this document. The only numbers collected so far are the functional counters of the CI 3-node loopback test (one trunk copy in, two fan-out copies out, positive `gmtp_bandwidth_saved_bytes_total`). Known gaps: IPv6-only native gateway (the raw backend is IPv4); a full cookie/anti-amplification exchange on `REQUEST` (allow-lists are the first gate); NAT keepalive timers are not yet a background task.

## 9. Troubleshooting

| Symptom | Cause | Fix |
| --- | --- | --- |
| `gmtp-connect` times out | `relayd` is not listening, or the allow-list dropped the peer or flowname | Check `--listen`, `allow-peer` / `allow-flow`, and stderr logs (`--log-level debug`) |
| Only one receiver gets DATA | Receivers used different flownames | Set `GMTP_SO_FLOWNAME` to the same 16-byte identity |
| `gateway raw sockets unavailable` | No `CAP_NET_RAW`, or not Linux | Run UDP-only, or grant the capability |
| `/metrics` connection refused | Metrics bind failed (port in use) or was bound to a different address | Use `--metrics 127.0.0.1:0` in tests, or inspect `relayd_metrics_port` |

Logs go to stderr. The metrics endpoint is the live trace of flows, receivers, loss and join latency.

## 10. Security

`relayd` listens on a UDP port that will accept `REQUEST`s from any peer if the allow-lists are empty (the lab default). In any Internet-facing or staging deployment, set `allow-peer`, `allow-target` and `allow-flow` so the daemon cannot be used as an open relay (spec section 8.2.1 and 11). The metrics socket binds to loopback by default. The Linux gateway uses raw sockets (`CAP_NET_RAW`) and always sends native packets from the host's own address (it does not spoof `ORIGIN`). There is no package signature yet. Report vulnerabilities as for the rest of the repository.

## 11. Uninstall

Stop and disable the service (`systemctl disable --now gmtp-relayd`, `launchctl bootout`, `service gmtp_relayd stop`, or `winsw uninstall`), remove the unit file, the binary, and `/etc/gmtp/relayd.conf`. Nothing else is installed. `gmtp-relayd --version` must then fail with "command not found".

## 12. References

1. [Issue #65](https://github.com/leandromsales/gmtp/issues/65) — portable `relayd` and UDP/IP-100 gateway.
2. [GMTP over UDP](../spec/gmtp-over-udp.md) — Profile 1 shim, unicast tree, gateway (section 9).
3. [ADR-0001](../architecture/multi-os.md) — repository layout (`relayd/` at the root) and HAL contract.
4. [libgmtp](libgmtp.md) — user-space sender/receiver API used by the 3-node test.
5. [IANA IP protocol 100](../iana-protocol-100.md) — native protocol number; 254 stays experimental.
6. [OpenMetrics](https://github.com/prometheus/OpenMetrics/blob/main/specification/OpenMetrics.md) — text format of `GET /metrics`.
7. [WinSW](https://github.com/winsw/winsw) — sample Windows service wrapper.
