# libgmtp

Portable user-space library that speaks GMTP-over-UDP Profile 1
([`docs/spec/gmtp-over-udp.md`](../spec/gmtp-over-udp.md)) on top of the
shared core (`core/`, `transport/udp/`). Issue
[#64](https://github.com/leandromsales/gmtp/issues/64). Layout and
licence: ADR-0001 (`docs/architecture/multi-os.md`).

This page is the API reference generated from
`lib/libgmtp/include/gmtp/libgmtp.h`.
The implementation lives in `lib/libgmtp/`.

## Status

libgmtp 0.1.0 (soname 0; the ABI may still change until 1.0) builds and
has loopback tests on the Linux, FreeBSD, macOS and Windows runners of
the #68 matrix, plus a compile-only Android NDK build. IPv4 is required;
IPv6 loopback and IPv4 org-local multicast (239.192.0.0/14) are exercised
and skipped (exit 77) when the host cannot bind or join them.

Interoperability of a libgmtp sender or receiver with a Linux kernel GMTP
peer goes through the UDP gateway in portable
[`relayd`](relayd.md) ([#65](https://github.com/leandromsales/gmtp/issues/65)).
The 3-node libgmtp-over-UDP topology (sender, relayd, two receivers) is
exercised in CI; a live kernel-module loopback still needs `CAP_NET_RAW`
or the existing QEMU interop job.

## Install

```sh
cmake -S lib/libgmtp -B out/libgmtp
cmake --build out/libgmtp
cmake --install out/libgmtp   # header, static/shared library, pkg-config
pkg-config --cflags --libs libgmtp
```

Meson: `meson setup build && meson compile -C build` in `lib/libgmtp/`.
Licence: GPL-2.0-only until #92 is decided.

## Public API

Include `<gmtp/libgmtp.h>`. Call `gmtp_lib_init()` once (it is also
called automatically from `gmtp_socket_new`; it is a no-op after the
first success, and it performs `WSAStartup` on Windows). Call
`gmtp_lib_shutdown()` at process exit.

Version macros `GMTP_LIB_VERSION_MAJOR/MINOR/PATCH` and
`gmtp_lib_version()` / `gmtp_lib_version_string()` report 0.1.0.
`gmtp_lib_strerror()` maps a negative `enum gmtp_err` (the same codes
as the HAL contract) to a static English string.

### Event loop

| Function | Role |
| --- | --- |
| `gmtp_loop_new()` | Default multiplexer: `epoll` on Linux/Android, `kqueue` on macOS and FreeBSD, `WSAPoll` on Windows, `poll` otherwise. |
| `gmtp_loop_new_backend(name)` | Same, with an explicit name (`epoll`, `kqueue`, `wsapoll`, `poll`). `iocp` is accepted on Windows as an alias of `WSAPoll`; a true IOCP overlapped path is a later increment. Unknown or unavailable names return `NULL`. |
| `gmtp_loop_new_external(hooks, user)` | Drive I/O from an external loop (GStreamer/GLib). Hooks receive a POSIX fd or a Windows `SOCKET` cast to `intptr_t`. |
| `gmtp_loop_run(loop, timeout_ms)` | Block until a socket is readable or the timeout expires, then dispatch. |
| `gmtp_loop_wakeup(loop)` | Stop the current `gmtp_loop_run`. |
| `gmtp_loop_backend_name(loop)` | The backend actually in use. |
| `gmtp_loop_free(loop)` | Release the loop (sockets must already be freed or unregistered). |

A socket created with `gmtp_socket_new(NULL)` owns a private loop.
Passing an existing loop shares it.

### Sockets

`host` may be `NULL` or `"*"` (any), `"127.0.0.1"`, `"::1"`, a hostname,
or a literal. Port `0` requests an ephemeral UDP port.

| Function | Role |
| --- | --- |
| `gmtp_socket_new(loop)` | Allocate a socket. |
| `gmtp_bind(s, host, port)` | Bind the UDP underlay (dual-stack IPv6 when the host is unspecified). |
| `gmtp_connect(s, host, port)` | Send a GMTP `REQUEST` and, in blocking mode, wait for `REQUESTNOTIFY`. |
| `gmtp_listen(s, backlog)` | Accept incoming `REQUEST`s. |
| `gmtp_accept(s)` | Return a child socket that shares the listening UDP port, and send `REQUESTNOTIFY`. Returns `NULL` on timeout or if nothing is pending in non-blocking mode. |
| `gmtp_send` / `gmtp_recv` | Transfer the application payload of a GMTP `DATA` packet. Returns the byte count or a negative `gmtp_err`. |
| `gmtp_getsockname` / `gmtp_getpeername` | Fill a `struct gmtp_lib_endpoint` (family 4 or 6, 16-byte address, UDP port in host order, scope id). |
| `gmtp_join_mcast` / `gmtp_leave_mcast` | IPv4 or IPv6 multicast group membership. |
| `gmtp_set_nonblock` / `gmtp_set_recv_timeout` | Non-blocking I/O, or a receive timeout in milliseconds. |
| `gmtp_socket_free(s)` | Close and free. Accepted children may be freed before or after the listener; the UDP socket is released with the last reference. |

The lab UDP port used in tests and examples is `GMTP_LIB_LAB_PORT`
(61230), from the Profile 1 specification.

### Socket options (`gmtp_setsockopt` / `gmtp_getsockopt`)

| Option | Type | Notes |
| --- | --- | --- |
| `GMTP_SO_FLOWNAME` | `uint8_t[16]` | Flow identity carried in every inner header. |
| `GMTP_SO_RELAY` | `struct gmtp_lib_endpoint` | Preferred relay endpoint (used by applications that talk to `relayd`). |
| `GMTP_SO_CUR_MSS` | `uint32_t` | Get only. Default 1152. |
| `GMTP_SO_GMTP_SPORT` / `GMTP_SO_GMTP_DPORT` | `uint16_t` | Inner GMTP ports (defaults 49200 and 2000). |
| `GMTP_SO_UNICAST` | `int` | Request the unicast tree (`UNICAST` shim option). |

### Sample tools

`gmtp-recv [host] <port>` listens for one client and prints the first
payload. `gmtp-send <host> <port> [message]` connects and sends one
message. They are built from `lib/libgmtp/examples/`.

## Tests

The CMake project under `tests/` builds `test_libgmtp` and registers:

* `libgmtp.api` — version, sockopts, error strings
* `libgmtp.loopback_v4` — live `127.0.0.1` handshake plus `DATA`
* `libgmtp.loopback_v6` — the same over `::1` (skip 77 if IPv6 is down)
* `libgmtp.mcast_v4` — join/leave `239.192.0.1` (skip 77)
* `libgmtp.ipv6_only_netns` — Linux-only; skip 77 without `CLONE_NEWNET`

ASan, UBSan and the other compiler flags of the #68 matrix apply because
the test is part of `tests/CMakeLists.txt`.

## Backends

OS-specific UDP code is confined to
`lib/libgmtp/backends/posix/udp.c` and
`lib/libgmtp/backends/winsock/udp.c`. Shared files under `lib/libgmtp/src/`
contain no `#ifdef` OS forks. A Network.framework (`NWProtocolFramer`)
backend, an XCFramework, and a true Windows IOCP overlapped wait can be
added later without changing the public API.
