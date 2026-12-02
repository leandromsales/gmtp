# libgmtp

Portable user-space GMTP-over-UDP (Profile 1) library. Issue
[#64](https://github.com/leandromsales/gmtp/issues/64), ADR-0001
(`docs/architecture/multi-os.md`).

The library links the portable `core/` wire, address and hash helpers with
`transport/udp/` and a thin OS UDP backend:

* POSIX sockets (Linux, macOS, FreeBSD, Android NDK)
* Winsock2 (Windows)

Public header: [`include/gmtp/libgmtp.h`](include/gmtp/libgmtp.h).
API reference: [`docs/platforms/libgmtp.md`](../../docs/platforms/libgmtp.md).

## Build

```sh
cmake -S lib/libgmtp -B out/libgmtp
cmake --build out/libgmtp
cmake --install out/libgmtp
pkg-config --cflags --libs libgmtp
```

The test suite (loopback IPv4/IPv6, multicast join/leave) is hooked into
the existing CMake project under `tests/`:

```sh
cmake -S tests -B out/tests && cmake --build out/tests
ctest --test-dir out/tests -R libgmtp --output-on-failure
```

A Meson wrapper lives in `meson.build` (`meson setup` / `meson compile`
in this directory).

Sample tools: `gmtp-send` and `gmtp-recv`.

```sh
./gmtp-recv 127.0.0.1 61230
./gmtp-send 127.0.0.1 61230 'hello'
```

Licence: GPL-2.0-only (pending #92). Interoperability with the Linux
kernel GMTP receiver over the UDP gateway is issue #65.
