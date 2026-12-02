# GMTP GStreamer plugin (`gst-plugin-gmtp`)

| Field | Value |
| --- | --- |
| Status | Prototype |
| Strategy | One plugin, two transports: Linux kernel `SOCK_GMTP` sockets, and portable `libgmtp` (GMTP-over-UDP) |
| Code | [`app/gstreamer/gst-plugin-gmtp/`](https://github.com/leandromsales/gmtp/tree/main/app/gstreamer/gst-plugin-gmtp) (issue [#66](https://github.com/leandromsales/gmtp/issues/66) kept the sources here so the QEMU demo path `src/.libs/libgstgmtp.so` stays valid; [#19](https://github.com/leandromsales/gmtp/issues/19) Meson support is in the same tree) |
| Tested versions | GStreamer 1.26.2 (Debian 13 / Ubuntu 24.04), Meson 1.7, GCC 14.2; Autotools kernel-only build also checked with `-Werror` |
| Licence | AGPL-3.0-only for the plugin; the libgmtp backend statically links GPL-2.0-only `libgmtp` (pending [#92](https://github.com/leandromsales/gmtp/issues/92)) |
| Issues | [#66](https://github.com/leandromsales/gmtp/issues/66), [#19](https://github.com/leandromsales/gmtp/issues/19), kernel demo [#17](https://github.com/leandromsales/gmtp/issues/17) |
| Last verified | 2026-12-02 (America/Sao_Paulo), Meson `gst-inspect-gmtp` and `gmtp-udp-loopback` tests, plus Autotools `./autogen.sh && make CFLAGS="-O2 -g -Werror"` |

## 1. Architecture

`gmtpserversink`, `gmtpclientsrc`, `gmtpserversrc` and `gmtpclientsink` share one connection helper. The `transport` property selects the backend:

- `auto` (default): if `relay` is set, use libgmtp; otherwise try a Linux kernel `SOCK_GMTP` socket when that backend was compiled in, and fall back to libgmtp.
- `kernel`: Linux kernel sockets only (`socket(AF_INET, SOCK_GMTP, IPPROTO_GMTP)`). Needs a `CONFIG_GMTP` kernel at run time. Not built on non-Linux hosts.
- `udp`: portable `libgmtp` (GMTP-over-UDP Profile 1). No Linux kernel headers are required.

The Autotools build is kernel-only and is what [`app/gstreamer/demo/run-qemu-demo.sh`](https://github.com/leandromsales/gmtp/blob/main/app/gstreamer/demo/run-qemu-demo.sh) and the QEMU interop job load from `src/.libs/libgstgmtp.so`. The Meson build on Linux includes both backends in the same plugin.

```mermaid
flowchart LR
  appsrc[appsrc / filesrc] --> snk[gmtpserversink]
  snk -->|transport=kernel| k[Linux SOCK_GMTP]
  snk -->|transport=udp or auto fallback| u[libgmtp GMTP-over-UDP]
  k --> r[optional in-path GMTP-Inter]
  u --> d[optional relayd]
  r --> src[gmtpclientsrc]
  d --> src
  src --> sink[appsink / filesink]
```

## 2. Prerequisites

- GStreamer 1.20 or newer (development files for `gstreamer-1.0` and `gstreamer-base-1.0`; `gstreamer-app-1.0` for the loopback test).
- Meson 1.0+ and Ninja, or Autotools (`autoconf`, `automake`, `libtool`) for the Linux kernel demo.
- For `transport=kernel`: a Linux kernel built with `CONFIG_GMTP` (see [`linux-rt.md`](linux-rt.md) and the QEMU demo README).
- For `transport=udp`: nothing beyond a normal userspace UDP stack; IPv4 loopback is enough for the CI test.

No paid SDKs, certificates or runners are used.

## 3. Build

Meson (Linux, macOS, Windows, FreeBSD), from the repository root:

```sh
meson setup out/gst-gmtp app/gstreamer/gst-plugin-gmtp
meson compile -C out/gst-gmtp
meson test -C out/gst-gmtp --print-errorlogs
export GST_PLUGIN_PATH=$PWD/out/gst-gmtp
gst-inspect-1.0 gmtp
```

Meson options: `-Dlibgmtp=enabled|disabled` (default enabled) and `-Dkernel=auto|enabled|disabled` (auto means "on Linux only").

Autotools, Linux kernel-only, same artefact path the QEMU demo expects:

```sh
sudo apt install build-essential autoconf automake libtool pkg-config \
  libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev gstreamer1.0-tools gstreamer1.0-plugins-base
cd app/gstreamer/gst-plugin-gmtp
./autogen.sh
make CFLAGS="-O2 -g -Werror"
export GST_PLUGIN_PATH=$PWD/src/.libs
gst-inspect-1.0 gmtp
```

The CI job `gstreamer-plugin` runs both builds on Linux and the Meson path on the other desktop OSes.

## 4. Install

`meson install` (or `make install` from Autotools) copies the plugin into the GStreamer plugin directory for that prefix. For development, set `GST_PLUGIN_PATH` as above and run `gst-inspect-1.0 gmtp`. The plugin reports version 0.5.0.

## 5. Usage

Common properties (every element):

| Property | Default | Meaning |
| --- | --- | --- |
| `transport` | `auto` | `auto`, `kernel` or `udp` (see above). |
| `relay` | empty | GMTP-over-UDP relay as `host:port` or `[IPv6]:port`. When set, clients connect through that relay and `transport=auto` selects libgmtp. |
| `flowname` | `1234567812345678` | Up to 16 bytes, zero padded. Server and clients of one stream must agree. |
| `max-tx-rate`, `media-rate` | `0` | Bytes/s; `0` keeps the backend default. Applied on the kernel backend (`SOL_GMTP` sockopts); stored for libgmtp as well. |
| `port` | `5001` | Server listen port, or the port the client connects to (inner GMTP port on the kernel backend, UDP port on libgmtp). |
| `close-socket` | `true` | Close the connection when the element stops. |

`gmtpserversink` also has `chunk-size` (default 1316), `min-clients`, `wait-connections`, and the read-only `bytes-sent`, `packets-sent`, `num-clients`. Sources have `caps`, `idle-timeout`, `bytes-received`, `packets-received`. Client elements have `host` and `connect-retries`.

Sources are live, in TIME format, with `do-timestamp`. Sinks disable clock-sync and async preroll so a live upstream does not deadlock in `PAUSED`.

GMTP-over-UDP loopback:

```sh
gst-launch-1.0 -e audiotestsrc num-buffers=30 is-live=true ! \
  gmtpserversink transport=udp port=61230 wait-connections=true min-clients=0
# and in another process:
gst-launch-1.0 gmtpclientsrc transport=udp host=127.0.0.1 port=61230 \
  ! fakesink
```

Kernel pipelines (Linux with `CONFIG_GMTP`) are unchanged; see [`app/gstreamer/gst-plugin-gmtp/README.md`](https://github.com/leandromsales/gmtp/blob/main/app/gstreamer/gst-plugin-gmtp/README.md) and the [QEMU demo](https://github.com/leandromsales/gmtp/blob/main/app/gstreamer/demo/README.md).

## 6. GStreamer demo

The in-tree QEMU demo (`app/gstreamer/demo/run-qemu-demo.sh`, CI job `interop`) still builds the Autotools kernel plugin and boots a `CONFIG_GMTP` guest. That path is unchanged: `transport=auto` opens a kernel socket inside the guest.

The portable path is the Meson `gmtp-udp-loopback` test: `appsrc ! gmtpserversink transport=udp` to `gmtpclientsrc transport=udp ! appsink` on `127.0.0.1`, checking eight 400-byte datagrams end to end.

## 7. Interoperability

- Linux kernel GMTP (IP protocol 100, or 254 with `GMTP_IPPROTO=254`) through the Autotools plugin and QEMU interop.
- `libgmtp` 0.1.0 / GMTP-over-UDP Profile 1, including a `relay` property that points clients at portable [`relayd`](relayd.md).
- Kernel-to-UDP translation remains the job of `relayd`'s optional gateway, not of the plugin itself.

## 8. Performance and limits

- Datagrams are capped at 1400 bytes (kernel) or the libgmtp MSS (default 1152). GMTP has no in-protocol fragmentation.
- One flow per element. Multi-rendition / ABR is [#48](https://github.com/leandromsales/gmtp/issues/48). Sharing one socket between processes is [#18](https://github.com/leandromsales/gmtp/issues/18).
- The kernel backend is IPv4 only, as before. The libgmtp backend accepts IPv4 and IPv6 hosts.

## 9. Troubleshooting

| Symptom | Cause | Fix |
| --- | --- | --- |
| `socket(AF_INET, SOCK_GMTP, ...) failed` | No `CONFIG_GMTP` in this kernel, or `transport=kernel` on a Meson build that should have used UDP | Use `transport=udp`, or boot a GMTP kernel / the QEMU demo |
| `transport=udp was requested, but this build ...` | Autotools kernel-only plugin | Build with Meson |
| Pipeline stuck in `PAUSED` with a live source | Older plugin waited for sink preroll | 0.5.0 disables async preroll on the GMTP sinks |
| `gst-inspect-1.0 gmtp` does not list the plugin | `GST_PLUGIN_PATH` does not include the build directory | Export `GST_PLUGIN_PATH` as in the build section |

Plugin logs: `GST_DEBUG=gmtp*:4,gmtpserversink:5,gmtpclientsrc:5`.

## 10. Security

The plugin opens unicast UDP or GMTP sockets on the configured port. There is no authentication in Profile 1. Bind to a loopback or an isolated network for tests; do not expose a listen port to the public Internet without an allow-list in front of it. Report vulnerabilities privately to the maintainer listed in the repository `LICENSE`.

## 11. Uninstall

Remove the installed `libgstgmtp.so` / `gstgmtp.dll` from the GStreamer plugin directory (or drop `GST_PLUGIN_PATH`). The Autotools and Meson build directories can be deleted. Nothing is installed into the kernel by this plugin.

## 12. References

1. [GStreamer 1.x documentation](https://gstreamer.freedesktop.org/documentation/)
2. [`libgmtp.md`](libgmtp.md) — portable GMTP-over-UDP library
3. [`relayd.md`](relayd.md) — portable relay and kernel-to-UDP gateway
4. [GMTP-over-UDP specification](../spec/gmtp-over-udp.md)
5. Issue [#66](https://github.com/leandromsales/gmtp/issues/66) — portable GStreamer plugin
6. Issue [#19](https://github.com/leandromsales/gmtp/issues/19) — Meson conversion
7. [QEMU GStreamer demo](https://github.com/leandromsales/gmtp/blob/main/app/gstreamer/demo/README.md)
