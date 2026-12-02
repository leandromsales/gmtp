# ADR-0001: Shared GMTP core, HAL contract and multi-OS repository layout

| Field | Value |
| --- | --- |
| Status | **Proposed**. Becomes Accepted when GMTP-REV approves the PR for #60 (PR #127, `Refs #60`) |
| Issue | #60 (epic #58, milestone M0 Foundations) |
| Date | 2 December 2026 (America/Maceio, UTC-3) |
| Author | GMTP-CRO (research role of the GMTP program of Leandro Melo de Sales) |
| Feasibility review | GMTP-CTO |
| Review | GMTP-REV |
| Licence decision | Leandro Melo de Sales (#92). **Default until he decides: `GPL-2.0-only`** (section 12) |
| Code inspected | `leandromsales/gmtp` `origin/main` at `5a471568d` (2 December 2026, after PRs #122, #123, #124, #126, #128, #129, #130 and #131). The C sources under `gmtp/` and `linux/` were identical to `1b37d38fa` (where this ADR was first written) through `82398e5f9` and `4f6db44fd`. PR #130 then changed `gmtp/common/net/gmtp/{Kconfig,gmtp-inter/build.c,gmtp-inter/gmtp-inter.c}`, host and ns-3 `ipv4.c`, and the linux patches: IANA protocol 100 is the default, and 254 is a compile-time Kconfig option (`CONFIG_GMTP_IPPROTO_EXPERIMENTAL`). `git diff --stat 1b37d38fa 5a471568d -- gmtp linux` is those files plus `linux/AGENTS.md` and `linux/patches/README.md`. Inventory counts in section 1.2 are from this SHA |
| Normative artifacts | `hal/include/gmtp_hal.h` (HAL contract 0.3), `hal/mock/` (reference mock), `tests/unit/hal/test_hal_mock.c`, `tests/ci/check-core-hygiene.sh` with `tests/ci/hygiene-selftest.sh` and `tests/ci/fixtures/hygiene/`, `tests/ci/env_stub.h`, `hal/Makefile`; informative: `docs/architecture/multi-os-inventory.sh` |

Words in capitals (MUST, MUST NOT, SHOULD, MAY) have their RFC 2119 meaning. Sections 4 to 12 are normative; sections 1, 2, 13 and 14 are informative. Statements marked **[assessment]** are engineering judgement, not measurements.

## 1. Context: what the code is today

All facts in this section were read from the repository at `5a471568d`. The C sources under `gmtp/` and `linux/` match `1b37d38fa` except for the protocol-number change of PR #130 (header row). Counts in the "Inventory" column are lines matched by `grep -rInE <pattern>` over `gmtp/common/net/gmtp` plus the three host-only files `gmtp/host/net/gmtp/{gmtp.h,ipv4.c,proto.c}`; the exact pattern of every row is in `docs/architecture/multi-os-inventory.sh`, which prints the column again (`sh docs/architecture/multi-os-inventory.sh`). Other numbers in the table (`GMTP_SKB_CB` size, `HZ / 20`) are read from the code cited next to them. They are an inventory to size the work, not exact call counts.

### 1.1 Size and placement

| Part | Files | Lines (`wc -l`) |
| --- | --- | --- |
| `gmtp/common/net/gmtp/*.{c,h}` (input, output, timer, minisocks, sockopt, hashtables, compat) | 10 | 3,228 |
| `gmtp/common/net/gmtp/mcc/` (GMTP-MCC, TFRC-derived) | 8 | 1,839 |
| `gmtp/common/net/gmtp/gmtp-inter/` (relays, GMTP-UCC) | 12 | 3,772 |
| `gmtp/common/net/gmtp/hash/` (client/relay/server tables) | 5 | 1,013 |
| `gmtp/host/net/gmtp/{gmtp.h,ipv4.c,proto.c}` (host copies; `ns3/` has its own) | 3 | 3,313 |
| **Total built by the host kernel** | | **13,165** |

The issue's "~12.8k LoC" figure came from the OS-support study at an older commit (`ab013de4e`, counted with `git grep -c ""`); the figure above is the current one. The uapi and registration headers live in `linux/patches/<tree>/include/{linux,uapi/linux,net/netns}/gmtp.h` and are copied into each kernel checkout by `linux/checkout-trees.sh`.

`gmtp/host/net/gmtp` and `gmtp/ns3/net/gmtp` are mostly symlinks into `gmtp/common/net/gmtp`; `gmtp.h`, `ipv4.c` and `proto.c` are separate regular files per tree (`gmtp/AGENTS.md`). The two kernels are the host tree (netdev `net-next`, Linux 7.3.0-rc5) and the DCE/NUSE library (Linux 5.10.47); `gmtp_compat.h` hides the API differences between them.

### 1.2 Kernel extension points and OS services the protocol uses

| Service | Where it is used today | Inventory |
| --- | --- | --- |
| Protocol registration | `ipv4.c`: `proto_register`, `inet_add_protocol(&gmtp_protocol, GMTP_IPPROTO)`, `inet_register_protosw` and their removal; ABI `SOCK_GMTP` 7, `SOL_GMTP` 300, default `IPPROTO_GMTP`/`GMTP_IPPROTO` 100, 254 only with `CONFIG_GMTP_IPPROTO_EXPERIMENTAL` (`Kconfig`, `linux/patches/*/registration.diff`, `docs/iana-protocol-100.md`) | 9 |
| Connection-socket machinery | `inet_csk_*`, `inet_hash`, request socks, time-wait (`ipv4.c`, `minisocks.c`, `proto.c`) | 159 |
| State numbering | `enum gmtp_state` reuses TCP states (`GMTP_OPEN = TCP_ESTABLISHED`, ...) plus `GMTP_DELEGATED` (`include/linux/gmtp.h`) | n/a |
| Packet buffers | `struct sk_buff`; private control block `GMTP_SKB_CB` at `skb->cb[0]` (about 20 bytes, `host/net/gmtp/gmtp.h`); the relay rewrites hooked packets in place (`gmtp-inter/{input,output}-inter.c`: TTL, `ip_send_check`, `saddr`/`daddr`, MAC copies, `skb->dev`, `gh->dport`) and returns `NF_REPEAT` twice | 28 (`alloc_skb`/`skb_clone`/`skb_copy`), 39 (`skb_push/put/pull/reserve`) |
| Timers | `timer_list`, `timer_setup`, `mod_timer`, `sk_reset_timer`, `inet_csk_reset_xmit_timer`, `timer_delete(_sync)`; every periodic timer re-arms itself from its callback (`ucc.c`, `mcc-inter.c`, `timer.c`) | 66 |
| Time | `jiffies`; `ktime_get_real` (MCC and relay RTT/rate samples). On-wire time stamps are `jiffies_to_msecs(jiffies)` (`output.c`), i.e. 32-bit milliseconds of a monotonic clock | 60 (`jiffies`), 8 (`ktime_get_real`) |
| Memory | `kmalloc/kzalloc/kfree/kmem_cache`; `kmem_cache` slabs in `mcc/packet_history.c` and `mcc/loss_interval.c` | 110; `GFP_ATOMIC` 47, `GFP_KERNEL` 11 |
| 64-bit division | `div64_u64` in `scaled_div()` (`mcc/mcc_proto.h`) | |
| Locks | `spin_lock_bh` on `gmtp_client_table_lock` (`hash/hash_client.c`) and `gmtp_mcst_lock` (`gmtp-inter.c`); socket lock `bh_lock_sock` + `sock_owned_by_user` in every timer handler of `timer.c` (busy socket: retry in `HZ / 20`); no `rwlock`, no `mutex`, no `raw_spinlock`, no `preempt_disable` | 7 (`spin_lock*`) |
| RCU | all in Linux glue: route options, `sk_wq`, device iteration, `conn_request` | 19 |
| Deferred work | `gmtp_mc_join_worker` (`input.c`): `ip_mc_join_group()` needs RTNL, so a work item joins later when the caller cannot sleep | 3 |
| Randomness | `get_random_bytes` (relay id fallback, `proto.c`), `get_random_u32`, `secure_gmtp_sequence_number` (siphash + clock, `net/core/secure_seq.c` patch) | 4 |
| Node identity | `gmtp_build_relay_id()` (`proto.c`): MD5 (`crypto_shash`) over up to ten interface MAC addresses; uses a VLA `char buffer[buff_size]`; open issue #14 | |
| Routing and interfaces | `ip_route_connect`, `ip_route_output_flow`, `dev_get_by_index_rcu`, `gmtp_dev_ip` | |
| Multicast | `ip_mc_join_group` (`input.c`); no `ip_mc_leave_group` | 3 |
| On-path hooks (relays) | netfilter `NF_INET_PRE_ROUTING`, `LOCAL_IN`, `LOCAL_OUT`, `POST_ROUTING` (`gmtp-inter.c`) and `LOCAL_OUT` at end hosts (`ipv4.c`); verdicts `NF_ACCEPT` 45, `NF_DROP` 31, `NF_STOLEN` 1, `NF_REPEAT` 2 | 15 |
| Relay output | builds Ethernet + IPv4 headers itself (`gmtp-inter/build.c`: `ether_addr_copy` for FORWARD/BACKWARD/LOCAL directions, `ip_send_check`) and calls `dev_queue_xmit` | |
| Checksums | `skb_checksum` once in `gmtp_check_packet` (`input.c`); IPv4 header checksums by `ip_send_check`. **The GMTP header has no checksum field** (`struct gmtp_hdr`) | |
| Logging | `printk`, `pr_*` and `gmtp_print*` | 347 |
| Globals | `gmtp_info` (`proto.c`), `gmtp_inter` (`gmtp-inter.c`), static hook and lock objects | |
| IPv6 | none (`ipv6`/`in6_addr`: 0 lines) | 0 |

### 1.3 Wire format facts that constrain the core

1. `struct gmtp_hdr` (uapi) mixes `__u8` and `__be16` bitfields. Compiled with GCC 14.2 on x86-64 (replica of the uapi structs with `<stdint.h>` types), `sizeof` is 36, `sport` is at offset 6, `seq` at 12, `transm_r` at 16, `flowname` at 20. The ASCII diagram in the uapi header puts `sport` at offset 4, so the diagram and the C layout disagree (issue #24 reports the same). The kernel itself says `GMTP_FIXED_HDR_LEN 36 /* theoretically: 32 bytes, In fact: 36 bytes */` (`gmtp/host/net/gmtp/gmtp.h`).
2. Bitfields on `__be16` are not converted to network order, and the senders assign `seq`, `transm_r`, `hdrlen`, `server_rtt` and the time stamps in host order (`output.c`: `gh->seq = gcb->seq`, `gh->transm_r = (__be32) gp->tx_media_rate`), while ports and IPv4 addresses come from network-order sources. The bytes on the wire therefore depend on the compiler's bitfield allocation and on host endianness; on every platform GMTP has run on (x86-64) those fields are little-endian. PR #125 (`docs/spec/gmtp-over-udp.md` sections 5.1 and 5.2, head `579adf382`, open at the time of writing) writes this image down octet by octet as **Profile 1**: 36 octets, padding at octet 1 and octets 10 and 11, `sport` and `dport` big-endian at 6 and 8, `seq` and `transm_r` little-endian at 12 and 16, `flowname` at 20.
3. Variable headers carry compiler padding: `gmtp_hdr_reqnotify` is 36 bytes with `mcst_addr` at offset 4; `gmtp_hdr_feedback` (`__be32` + `__u8`) is 8 bytes; `gmtp_hdr_relay` is 20; `gmtp_hdr_delegate` is 24.
4. `app/tests/gmtp_hdr_test.c` defines `GMTP_PKT_DATA 1`, `GMTP_PKT_REGISTER_REPLY 7`, `GMTP_PKT_ROUTE_NOTIFY 8` and `GMTP_PKT_INVALID 16`, while the uapi `enum gmtp_pkt_type` gives `GMTP_PKT_DATA = 8`, `GMTP_PKT_REGISTER_REPLY = 4`, `GMTP_PKT_ROUTE_NOTIFY = 5` and `GMTP_PKT_INVALID = 21`. The test only exercises its own mirror of the bounds check, so it still passes, but its numbers must not be reused as test vectors.
5. The browser reference codec merged in PR #122, `app/web/src/gmtp-wire.mjs`, encodes a **different** header: 32 bytes (`GMTP_FIXED_HDR_LEN = 32`, line 14), all fields in network order, `sport` at offset 4 (line 84: `dv.setUint16(4, sport); dv.setUint16(6, dport);`), following the uapi ASCII diagram. Its header comment says it "must stay byte-identical to the C core (golden vectors, #67)", and `docs/web-browser-gmtp.md` section 4.1 says the C core and #67 are the authority. A browser node using it today would not interoperate with a kernel node; PR #125 records the same finding (its note N8) and recommends encoding Profile 1. Section 11 fixes which layout is canonical; the codec change itself belongs to #115/#24 (section 15, item 3).

### 1.4 Browser track

PR #122 added the browser companion track of #58 (epic #114): AGPL-3.0-only web code under `app/web/` (wire codec, gateway core, four client transports, an Isolated Web App example) and `docs/web-browser-gmtp.md`. Its plan compiles **the portable core of this ADR to WebAssembly** (#115, "needs shared core #61") and carries one GMTP packet per WebTransport datagram (#116), WebRTC DataChannel message (#117) or WebSocket frame (#118) to a gateway that speaks real GMTP; a Chrome Isolated Web App may use Direct Sockets UDP and multicast instead (#119). The browser is therefore one more HAL port (sections 4.1, 6.15) with a datagram-channel transport (`GMTP_HAL_TP_DATAGRAM`, section 6.12), not a separate protocol implementation.

## 2. Decision drivers

1. Leandro's goal (#58, #60): the maximum amount of code shared by every implementation; OS-specific code only in OS-specific folders.
2. Targets with very different execution models: the Linux kernel (softirq, sleeping process context, `sk_buff`), PREEMPT_RT (spinlocks become sleeping locks), Windows user mode, raw IP and kernel (WSK, WFP, Winsock provider, NDIS), Android (NDK, GKI), Apple platforms, FreeBSD (user space, KLD, `pfil(9)`), Zephyr, NuttX, RIOT, lwIP and FreeRTOS+TCP.
3. The existing kernel build (host `net-next` and NUSE 5.10) must stay green at every step and behave bit for bit as today (#61, #67, #71).
4. Zero spend and no new dependencies for the core.
5. Precedent: MsQuic keeps one C protocol core and isolates each OS behind a platform layer (`src/platform/platform_posix.c`, `platform_winuser.c`, `platform_winkernel.c` and per-OS `datapath_*.c` files), serving user mode and the Windows kernel from the same core.

## 3. Decisions (summary)

| # | Decision | Section |
| --- | --- | --- |
| D1 | Split GMTP into a portable **core** (`core/`), a **HAL contract** (`hal/`), OS-free **UDP framing** (`transport/udp/`), user-space products (`lib/libgmtp/`, `relayd/`, `gst/gst-gmtp/`) and **adapters** under `os/<os>/<flavour>/`. Dependencies point only downwards: `os/* -> lib, relayd, gst -> transport -> core -> hal contract` | 4 |
| D2 | The core is a **sans-I/O event machine**: it never blocks, never sleeps, owns no thread and keeps no global state; every input (packet, timer, application call, hook) enters through a function call made by an adapter | 5.1, 7 |
| D3 | Core language: **C11, freestanding subset**, no libc beyond the C11 freestanding headers plus the four memory primitives through the HAL; no VLAs, no bitfields, no floating point, no 64-bit `/` | 5 |
| D4 | OS services are **link-time functions** (`gmtp_hal_*`), one implementation per build; packet I/O is a **per-instance ops table** (`struct gmtp_hal_transport_ops`) so one process can drive IP 100 and UDP at once (gateway, #65) | 6 |
| D5 | Packet buffers are an **opaque handle mapped zero-copy** to the native buffer (`sk_buff`, `mbuf`, `NET_BUFFER`, `pbuf`, `net_pkt`, a flat buffer) with explicit contiguity, headroom, sharing (`make_writable`) and ownership (`take`) rules | 6.10 |
| D6 | **Per-connection serialization belongs to the adapter** (socket lock); core-global tables use HAL locks with a fixed lock order | 8 |
| D7 | Timers are **one-shot, embedded, re-armed from the callback** for periodic use, exactly as the code does today | 6.5 |
| D8 | The wire codec uses **explicit byte offsets and shifts**, never C structs or bitfields; the canonical layout is the 36-byte header the kernel emits today (Profile 1 of PR #125, `sport` at offset 6; #24); golden vectors are captured from the current kernel first (#67). The 32-byte layout of `app/web/src/gmtp-wire.mjs` is not canonical | 11 |
| D9 | The IP protocol number is a **transport parameter**, default **100** (IANA), **254** as a compatibility option (#59); it is defined once in `core/include/gmtp/proto.h` | 11 |
| D10 | Existing `gmtp/`, `app/`, `linux/`, `site/` stay untouched until a migration PR moves one part; nothing is renamed or removed without such a PR | 10 |
| D11 | CI guard rules R1 to R9 (`tests/ci/check-core-hygiene.sh`, with its self-test), the standalone compiles of `gmtp_hal.h` and the mock tests **will run on every PR once #68 lands**; until then they run with `make -C hal check` | 9 |
| D12 | Licence: `core/`, `hal/`, `transport/` and `lib/` default to **`GPL-2.0-only`** until Leandro decides #92; **no file is added under `core/` before that decision is recorded on #60** | 12 |
| D13 | Hooks may **rewrite** a packet in place (`GMTP_HAL_PASS_REWRITTEN` + `struct gmtp_hal_hook_out`) under explicit lifetime rules H1 to H6 (`GMTP_HAL_REPEAT` replaces `NF_REPEAT`), because the relay does so today | 6.12 |

## 4. Target repository layout

### 4.1 Tree

```
core/                      portable C11, no OS headers (D3)
  include/gmtp/            public core headers: proto.h (IP number, #59), wire.h, core.h
  wire/                    header/option encode-decode with bounds checks (#7, #24)
  fsm/                     connection state machine, sequence/ack, timers' logic
  cc/mcc/                  GMTP-MCC (TFRC-derived, from gmtp/common/net/gmtp/mcc)
  cc/ucc/                  GMTP-UCC (from gmtp-inter/ucc.c)
  relay/                   GMTP-Inter decisions: relay table, election, reporters (pure)
  util/                    lists, hash tables, rings (replace list_head/hlist/sk_buff_head)
hal/
  include/gmtp_hal.h       the HAL contract (this ADR, section 6)
  mock/                    reference mock used by every core unit test
  Makefile                 header-check, test, hygiene, hygiene-selftest
transport/udp/             GMTP-over-UDP framing (#62), OS-free, same rules as core/
lib/libgmtp/               user-space socket-like API (#64)
  backends/posix/          HAL + datapath for Linux, Android, Apple, FreeBSD user space
  backends/winsock/        HAL + datapath for Windows user space
relayd/                    portable relay/cache daemon and IP-100/UDP gateway (#65)
gst/gst-gmtp/              portable GStreamer plugin on libgmtp (#66)
os/linux/{kernel,userspace,rt,demo}/
os/windows/{userspace,rawip,driver-wsk,wfp,winsock-provider,ndis,wsl2,demo}/
os/freebsd/{userspace,kmod,pfil,demo}/
os/apple/{xcframework,networkframework,demo}/
os/android/{ndk,jni,gki,demo}/
os/zephyr/{module,demo}/
os/embedded/{nuttx,riot,lwip,freertos-tcp,demo}/
os/web/{wasm,demo}/        browser port (#114, #115): WebAssembly HAL on JS imports; the
                           JS transports and gateway stay in app/web/ (PR #122)
tests/{unit,vectors,fuzz,integration,interop,ci}/
docs/architecture/         this ADR and later ADRs
docs/platforms/<os>.md     one document per platform (#69)
```

`gmtp/`, `app/` (including `app/web/`), `linux/`, `patches/`, `tools/`, `site/` and `docs/` keep their current content and meaning (root `AGENTS.md`).

### 4.2 Rules per folder

1. `core/` and `transport/udp/` MUST compile with no OS or C-library header (rules R1 to R9, section 9). They include only their own headers and `gmtp_hal.h`.
2. `hal/include/` holds only the contract. Implementations live with the OS they serve: `os/<os>/<flavour>/hal/` for kernels and RTOSes, `lib/libgmtp/backends/<api>/` for the user-space backends shared by several OSes (as #64 requires).
3. A file under `os/<os>/` MAY include anything from its OS and MUST NOT be included by any file outside `os/<os>/`.
4. Shared user-space code (`lib/`, `relayd/`, `gst/`) MAY use hosted C11 and the backend APIs, but OS-specific code paths (epoll, kqueue, IOCP, service wrappers) live in `lib/libgmtp/backends/` or `os/<os>/userspace/`, never in `#ifdef` blocks scattered through shared files.
5. Demos live in `os/<os>/demo/` and reuse `gst/gst-gmtp/` (#66); per-OS CI files live next to the port they test and are wired by #68.
6. A new port adds `os/<new-os>/`, a HAL implementation, a row in `docs/platforms/README.md` (#69) and an entry in the CI matrix; it does not edit `core/`. If it needs a contract change, the change goes to `hal/include/gmtp_hal.h` with a minor or major version bump (section 5.6) and an ADR update.

### 4.3 Build integration of the Linux kernel port

Kbuild builds `net/gmtp` inside the kernel trees, and today `gmtp/gmtp.sh --apply` symlinks the tracked sources into both trees. Migration (#71) extends that same mechanism: `gmtp.sh --apply` will also symlink `core/`, `hal/include/` and `os/linux/kernel/` sources into `net/gmtp/`, and the Makefile will compile them with `-DGMTP_HAL_ENV_LINUX_KERNEL`. No file is copied into a kernel checkout, which keeps the rule in `.cursor/rules/about-gmpt-source-code.mdc`.

## 5. Core language level and coding rules

### 5.1 Execution model

1. The core is a library of functions. It never blocks, never sleeps, never spins waiting for another context, never creates threads and never calls back into the application except through the socket upcalls (section 6.13).
2. The core keeps **no mutable global state**. Today's globals (`gmtp_info`, `gmtp_inter`, the hash tables) become fields of a `struct gmtp_core` instance passed to every call. This allows several instances per process (tests, `relayd` gateway) and, on Linux, one instance per network namespace later.
3. Allowed static data: `const` tables only.

### 5.2 Language

1. ISO C11 (ISO/IEC 9899:2011). Compilers: GCC and Clang with `-std=c11` (the Linux kernel port uses the kernel's own `-std=gnu11` and flags), MSVC with `/std:c11`, which is available from Visual Studio 2019 16.8.
2. Headers: only the freestanding headers of C11 section 4 paragraph 6 (`<float.h>`, `<iso646.h>`, `<limits.h>`, `<stdalign.h>`, `<stdarg.h>`, `<stdbool.h>`, `<stddef.h>`, `<stdint.h>`, `<stdnoreturn.h>`), and in practice only through `gmtp_hal.h`, which selects the environment (section 6.1). `memcpy`, `memmove`, `memset` and `memcmp` are reached as `gmtp_hal_memcpy` and friends: GCC requires a freestanding environment to provide exactly these four, the Linux kernel provides them in `<linux/string.h>`, and MSVC takes them from `<string.h>`. No other libc function is used (no `malloc`, `printf`, `errno`, `qsort`).
3. Forbidden constructs: VLAs (MSVC does not support them and does not plan to; the kernel documents them as deprecated and has removed them), bitfields and packed structs in any type that touches the wire or crosses an ABI, floating point (kernel), C11 `<stdatomic.h>` and `<threads.h>` (MSVC's C11 mode has no conforming atomics or threads), recursion, `setjmp`/`longjmp`, 64-bit `/` and `%` (32-bit Linux kernels have no libgcc helper; use `gmtp_hal_div64_u64`).
4. Integer types: `uint8_t` ... `uint64_t`, `int32_t`, `int64_t`, `size_t`, `bool`. Kernel short types (`u8`, `__be16`) are not used in `core/`. Network byte order exists only inside the wire codec, which reads and writes bytes.
5. Stack: no function SHOULD use more than 256 bytes of locals **[assessment]**; Linux kernel stacks are small and RTOS stacks smaller. Large state goes in the instance or connection structures.
6. Names: functions `gmtp_<module>_<verb>`, macros `GMTP_<MODULE>_<NAME>`, header guards `GMTP_<NAME>_H`. Every file starts with an SPDX line. New text is English (root `AGENTS.md`).

### 5.3 Error model

1. Functions return `int`: `0` (`GMTP_OK`) or a negative `enum gmtp_err` value (`gmtp_hal.h` section 3). Allocation failure is always `GMTP_ENOMEM`. Pointer-returning functions return `NULL` on failure.
2. Adapters translate native errors (`-errno`, `NTSTATUS`, `WSAGetLastError()`, lwIP `err_t`) to `enum gmtp_err` on the way in and back on the way out. The core never sees a native error code.
3. Broken invariants call `GMTP_HAL_ASSERT`, which reports through `gmtp_hal_assert_fail` and returns, so the core fails the current operation instead of crashing the host (kernel `WARN`, not `BUG`).

### 5.4 Memory rules

1. Every allocation is explicit through `gmtp_hal_alloc` or an object cache, may fail, and is checked. Allocation flags state whether the caller may sleep; the default (`0`) is "must not sleep", which matches the 47 `GFP_ATOMIC` call sites.
2. Timers, locks and work items are embedded in core structures (opaque storage), so creating a connection allocates once.
3. Embedded RTOS ports MAY back the allocator with fixed pools; the core documents the size of every object type in `core/include/gmtp/core.h` (#61) so the memory budget of a Zephyr or lwIP build can be computed (#104, #111).

### 5.5 Concurrency rules

See section 8. In short: the adapter serializes everything that touches one connection; the core protects its own global tables with HAL locks; lock order is fixed.

### 5.6 ABI and versioning

1. **HAL contract**: source-level contract, versioned `GMTP_HAL_VERSION_MAJOR.MINOR` (now **0.3**; 0.1 was the first draft of PR #127; 0.2 added the iface and hook metadata of #65/#71; 0.3 adds `rx_meta.ecn`, `tx_meta.ecn`, `GMTP_HAL_TX_F_ECN` and `GMTP_HAL_TP_CAP_ECN` for the CCID framework, #138). Core and adapter are compiled together, so there is no binary HAL ABI. **While the major number is 0**, any minor bump may change the contract incompatibly, and the core refuses to start (`GMTP_ENOTSUP`) unless the adapter reports the same major *and* minor number. From **1.0** (after this ADR is accepted and the first port, #71, lands), a minor bump only adds optional functions or members appended to ops tables (which carry `version` and `size`, so a newer core detects older tables), a major bump changes semantics, and the core accepts an adapter with the same major number and a minor number equal to or higher than its own.
2. **Wire protocol**: `GMTP_VERSION` (2-bit field, value 1 today in the uapi header). Any change to the 36-byte header or a packet layout is a wire change and needs a spec update and new golden vectors.
3. **Public user-space API** (`lib/libgmtp`, #64): semantic versioning with a shared-library soname; out of scope for this ADR.
4. **Linux socket ABI** (`SOCK_GMTP` 7, `SOL_GMTP` 300, socket option codes): unchanged by this ADR; `IPPROTO_GMTP` changes only through #59.

## 6. HAL contract (normative)

The contract is `hal/include/gmtp_hal.h`. This section states its meaning; if the two disagree, fix the disagreement in the same PR.

### 6.1 Environment

The header selects one environment: a port-provided header (`-DGMTP_HAL_ENV_HEADER="..."`, for the FreeBSD KLD and Windows WSK ports whose kernel headers this ADR does not prescribe), the Linux kernel (`-DGMTP_HAL_ENV_LINUX_KERNEL`; the kernel builds with `-nostdinc` and supplies `<linux/types.h>`), or C11 (default). Acceptance check of #60 (`make -C hal header-check`): `gcc` and `clang` with `-std=c11 -ffreestanding -Wall -Wextra -Werror -pedantic -fsyntax-only`; the same compilers with `-nostdinc -Wvla` against the port-header stub (`-DGMTP_HAL_ENV_HEADER='"tests/ci/env_stub.h"'`, which uses only compiler-predefined types and builtins), the path a FreeBSD or Windows kernel port takes; and `clang++`/`g++` with `-std=c++11 -Wall -Wextra -Werror -pedantic` on `gmtp_hal.h` and `gmtp_hal_mock.h` (`GMTP_HAL_STATIC_ASSERT` uses `static_assert` in C++). The compile with `-DGMTP_HAL_ENV_LINUX_KERNEL` against real kernel headers is assigned to #71. It was also compiled with Clang for i686, x86-64 Windows (MSVC target triple), ARMv7-M, RISC-V 32, AArch64 Apple and s390x (big-endian). A real MSVC build is added by #68; it has not been run yet.

### 6.2 Execution contexts

| Tag | Meaning | Linux | Windows kernel | FreeBSD kernel | User space | RTOS |
| --- | --- | --- | --- | --- | --- | --- |
| `[any]` | never sleeps; callable everywhere | any | IRQL <= DISPATCH_LEVEL | any non-interrupt context | any thread | any thread |
| `[atomic]` | packet, timer and hook paths | softirq / BH | DISPATCH_LEVEL | callout, netisr | event-loop thread | network thread |
| `[sleepable]` | may block | process context | PASSIVE_LEVEL | thread with sleep allowed | any thread | thread (not ISR) |

Every HAL function and every ops-table member carries one tag in the header. Timer callbacks (T2) and hooks (section 6.12) run in `[atomic]` context; deferred work runs in `[sleepable]` context (W1). Allocating functions are `[sleepable]` with `GMTP_HAL_ALLOC_MAY_SLEEP` and `[atomic]` otherwise. The core calls a `[sleepable]` function only from a `[sleepable]` entry point or from deferred work (section 6.8), never with a HAL lock held (L2); the mock enforces both (section 6.14).

### 6.3 Capabilities

`gmtp_hal_caps()` returns platform capabilities (`THREADS`, `SLEEPABLE`, `OBJ_CACHE`, `HW_RNG_SEED`); each transport ops table carries its own capabilities (`MCAST`, `ONPATH_HOOKS`, `NONLOCAL_SRC`, `IPV6`, `CSUM_OFFLOAD`, `L2_REUSE`, `HOOK_REWRITE`). The core MUST check a capability before using an optional operation, and MUST degrade cleanly: a transport without `ONPATH_HOOKS` cannot host an on-path relay, but `relayd` can still relay as an end point.

### 6.4 Clock

`gmtp_hal_now_ns()` is monotonic with 1 ms resolution or better. The core derives the on-wire 32-bit millisecond stamps with `gmtp_hal_now_ms32()` (same meaning as today's `jiffies_to_msecs(jiffies)`) and local intervals from `gmtp_hal_now_ns()`. Only differences of two `now_ms32()` values of the same node, computed modulo 2^32, are meaningful: the origin is arbitrary and Linux starts `jiffies` at `INITIAL_JIFFIES`, shortly before the 32-bit wrap (`include/linux/jiffies.h`), so the value is not "milliseconds since boot" and wraps early. Golden vectors (#67) MUST therefore mask time-stamp fields or set them through the mock clock. Today MCC and relays sample `ktime_get_real()` (wall clock) for local intervals; moving them to the monotonic clock changes nothing on the wire but removes jumps on wall-clock changes. #61 records this as an intended behaviour difference that golden vectors do not see.

### 6.5 Timers

Invariants T1 to T6 in the header. Periodic timers re-arm from their callback. `cancel()` maps to `timer_delete`, `cancel_sync()` to `timer_delete_sync`; `cancel_sync()` is `[sleepable]` (T4) because waiting for a running callback is not possible at Windows `DISPATCH_LEVEL` or in an RTOS ISR-deferred context. An expiry that would overflow the clock saturates (T5), and a timer is initialised once and destroyed once (T6: `timer_setup()` on a pending Linux timer corrupts the timer wheel; the mock rejects a second `init()` with `GMTP_EINVAL`). Callbacks run `[atomic]` and enter the connection through `sock_ops.enter()` (S1, S2), which reproduces the current `bh_lock_sock` / `sock_owned_by_user` / retry-in-50-ms pattern of `timer.c` on Linux and is a plain mutex or a no-op elsewhere. Default opaque storage is 128 bytes; each adapter asserts at compile time that its native object fits and overrides `GMTP_HAL_TIMER_STORAGE_WORDS` if not.

### 6.6 Memory

`gmtp_hal_alloc(size, flags)` with `GMTP_HAL_ALLOC_MAY_SLEEP` and `GMTP_HAL_ALLOC_ZERO`; `gmtp_hal_free(NULL)` is a no-op; there is no `realloc`. Object caches map to `kmem_cache` (Linux), lookaside lists (Windows), `uma(9)` (FreeBSD) and `k_mem_slab` (Zephyr), or fall back to the allocator.

### 6.7 Locks and atomics

Invariants L1 to L4 in the header. On PREEMPT_RT a `spinlock_t` becomes a sleeping `rt_mutex`-based lock, and the `_bh` variants still disable softirq handlers (kernel "Lock types and their rules"); the contract allows that, because L2 already forbids sleeping calls inside the critical section and the core never disables preemption or interrupts. Atomics are four functions on a 32-bit counter, because MSVC's C11 mode has no conforming atomics and the kernel uses `atomic_t`; the core uses them only for statistics and reference counts.

### 6.8 Deferred work

`gmtp_hal_work_*` runs a function in `[sleepable]` context. Its first user is multicast join: `ip_mc_join_group()` needs RTNL and `input.c` already defers it to a work item when it cannot sleep. The contract makes this the general rule: an `[atomic]` path that needs a `[sleepable]` operation queues work. A work callback never runs concurrently with itself (W1), and `work_cancel_sync()` is never called from the work's own callback (W2), which would wait for itself.

### 6.9 Randomness and identity

`gmtp_hal_random_bytes` is cryptographically strong and cannot fail after start-up. `gmtp_hal_initial_seq` returns an initial sequence number that off-path attackers cannot predict; Linux keeps `secure_gmtp_sequence_number`. `gmtp_hal_node_id` returns the stable 16-byte relay id (`GMTP_RELAY_ID_LEN`); the algorithm itself is #14's decision, so the contract fixes only length and stability. Because the node id moved behind the HAL, the core needs no MD5 or other hash.

### 6.10 Packet buffers

Invariants P1 to P5 in the header. A handle is either **owned** by the core (from `alloc`, `clone`, `copy`, `gmtp_core_input()`, or `gmtp_hal_pkt_take()` in a hook) or **borrowed** (the packet of a running hook, H3). Writes are allowed only to bytes that are private to the handle (P3): everything from `alloc()` and `copy()` is private; a clone, and a hooked packet the stack may have cloned (`skb_cloned()`, checked today in `gmtp-inter/build.c`), becomes writable for its first *n* bytes through `gmtp_hal_pkt_make_writable(pkt, n, flags)`, which may reallocate (P2) and leaves the packet unchanged and valid when it fails. `push()`/`put()` on a shared packet return `NULL`. `clone()` and `copy()` copy the CB (as Linux `__copy_skb_header()` does for `skb_clone` and `skb_copy`); `alloc()` and `take()` start with a zeroed CB; a borrowed packet has no CB (`gmtp_hal_pkt_cb()` returns `NULL`, P5 and H4). `pkt_alloc()` returns `NULL` when `headroom + len` overflows. All packet functions are `[any]`, except that `alloc`, `clone`, `copy` and `make_writable` are `[sleepable]` with `GMTP_HAL_ALLOC_MAY_SLEEP`. Native mapping:

| Port | Native buffer | `contig(n)` | `clone` / `copy` | `make_writable(n)` | `copy_out` / `copy_in` |
| --- | --- | --- | --- | --- | --- |
| Linux, PREEMPT_RT, Android GKI | `struct sk_buff` | `pskb_may_pull` + `skb->data` | `skb_clone` / `skb_copy` | `skb_ensure_writable`, or `pskb_expand_head` as `gmtp-inter/build.c` does | `skb_copy_bits` / `skb_store_bits` |
| FreeBSD KLD | `struct mbuf` chain (`mbuf(9)`) | `m_pullup` | `m_copym` / `m_dup` | `m_unshare` + `m_pullup` | `m_copydata` / `m_copyback` |
| Windows WSK, WFP, NDIS | `NET_BUFFER_LIST` / `NET_BUFFER` | `NdisGetDataBuffer` (with storage) | WFP clone / allocate and copy | private copy; hooked packets are cloned and re-injected (H5) | MDL walk |
| User space (libgmtp, relayd), browser WASM | flat buffer with headroom | pointer | refcount / copy | copy when shared | `memcpy` |
| lwIP 2.1 (FreeRTOS+TCP, NuttX and RIOT have their own equivalents) | `struct pbuf` chain | `pbuf_get_contiguous`; `pbuf_add_header` / `pbuf_remove_header` for push/pull | `pbuf_ref` / `pbuf_clone` | `pbuf_clone` when referenced more than once | `pbuf_copy_partial` / `pbuf_take_at` |
| Zephyr | `struct net_pkt` | `net_pkt` data access API | `net_pkt_clone` / `net_pkt_shallow_clone` | `net_pkt_clone` when shallow | `net_pkt_read` / `net_pkt_write` |

The table lists candidate primitives for each port issue (#71, #78, #79, #81, #97, #102, #106 to #109) to confirm; the contract does not depend on any one of them. Metadata (addresses, ports, interface, receive time) is passed beside the packet (`struct gmtp_hal_rx_meta`, `struct gmtp_hal_tx_meta`), not stored in it, because native control blocks differ in size (`skb->cb` is 48 bytes on Linux and partly used by the IP layer). The core keeps its own per-packet state in `gmtp_hal_pkt_cb()` (32 bytes; today's `struct gmtp_skb_cb` is about 20) while it owns the packet. Today `GMTP_SKB_CB` sits at `skb->cb[0]`, the same bytes the IP layer uses for its control block, and the relay writes `GMTP_SKB_CB(skb)->jumped` inside a `PRE_ROUTING` hook before returning `NF_ACCEPT` (`gmtp-inter/input-inter.c`, `jump_over_gmtp_intra()`); under this contract that state moves into core relay state or is written after `take()`. Where the Linux adapter keeps the 32 core bytes (after the IP layer's part of `skb->cb`, or in side storage if they do not fit next to `struct inet6_skb_parm`) is checked by GMTP-CTO in #71 (section 15, item 2(d)).

Checksums: the GMTP header has no checksum today. `gmtp_hal_pkt_csum()` and `gmtp_hal_csum_buf()` accumulate an RFC 1071 sum (accelerated by `skb_checksum`/`csum_partial` on Linux) into an **opaque** `gmtp_hal_csum_t` (C1): the core starts from `GMTP_HAL_CSUM_INIT`, passes partial sums back, and reads a value only through `gmtp_hal_csum_fold()`. Chaining is exact for any offsets and lengths, odd ones included (C2: the adapter records byte parity in the partial sum; Linux has `csum_block_add()` for that). `fold()` returns the 16-bit one's-complement sum of the concatenated bytes read as big-endian 16-bit words, as a host integer; the on-wire field is its complement written most significant byte first (C3). The test vectors in `tests/unit/hal/test_hal_mock.c` cover the RFC 1071 example (`0xddf2`), an odd length (`00 01 f2` gives `0xf201`), an odd offset (`0xf2dd`), every split point of a chained sum, and the end-around carry of an odd tail byte (`0xffffffff` plus `ff` gives `0x0000ff00`, the case the 0.1 mock got wrong). `GMTP_HAL_RX_F_CSUM_OK` says a lower layer (for example UDP) verified its checksum; `GMTP_HAL_TX_F_CSUM_PARTIAL` asks an offload-capable transport to finish one. The GMTP-over-UDP spec (#62) decides what is checksummed.

### 6.11 Addresses

`struct gmtp_hal_addr` holds IPv4 or IPv6 (16 bytes plus scope id) in network byte order from day one, so IPv6 (#63) does not change the contract. Ports are host byte order in HAL calls.

### 6.12 Transports

`struct gmtp_hal_transport_ops` is a per-instance table: `tx_headroom`, `tx` (consumes the packet), `route_lookup`, `iface_addr`, optional `mcast_join/leave` (`[sleepable]`) and optional `hook_register/unregister`. Three kinds exist: `GMTP_HAL_TP_IP_RAW` (native IP protocol, number from section 11), `GMTP_HAL_TP_UDP` (#62) and `GMTP_HAL_TP_DATAGRAM` (one GMTP packet per message of an established datagram channel to a gateway: WebTransport datagram, WebRTC DataChannel message or WebSocket frame, as in `docs/web-browser-gmtp.md` section 4.3; no hooks, no multicast; #115 to #118). A gateway (#65) holds one of each.

`tx_meta.ref_pkt` is borrowed for the duration of `tx()` only: the adapter reads the link-layer data it needs before `tx()` returns and keeps no pointer. It may be the packet being sent; otherwise the caller still owns it after `tx()`.

On-path hooks reproduce netfilter's four relay hook points. The hook function is `verdict fn(arg, point, pkt, const struct gmtp_hal_hook_meta *meta, struct gmtp_hal_hook_out *out)`. Verdict mapping:

| `enum gmtp_hal_verdict` | Linux netfilter | FreeBSD `pfil(9)` | Windows WFP callout |
| --- | --- | --- | --- |
| `GMTP_HAL_PASS` | `NF_ACCEPT` | `PFIL_PASS` | `FWP_ACTION_PERMIT` (or `CONTINUE`) |
| `GMTP_HAL_DROP` (adapter frees) | `NF_DROP` | `PFIL_DROPPED` | `FWP_ACTION_BLOCK` |
| `GMTP_HAL_CONSUMED` (core called `take()`) | `NF_STOLEN` | `PFIL_CONSUMED` | `FWP_ACTION_BLOCK` with `FWPS_CLASSIFY_OUT_FLAG_ABSORB` after cloning |
| `GMTP_HAL_PASS_REWRITTEN` (adapter applies `out`, then passes) | rewrite IP header, `ip_send_check`, link-layer action, device, then `NF_ACCEPT` | rewrite the chain (the hook gets `struct mbuf **`), then `PFIL_PASS` | clone, rewrite, re-inject the clone, `BLOCK` + `ABSORB` the original (H5) |
| `GMTP_HAL_REPEAT` (adapter applies `out` if set, calls the same hook again) | the adapter loops; it does **not** return `NF_REPEAT` (see below) | the adapter loops around the `pfil` hook | the adapter loops around the callout (H6) |

**In-place rewrites and what they cover.** The relay hooks in `gmtp-inter/{input,output}-inter.c` change hooked packets and let them continue. Under the contract the core changes only GMTP header bytes, after `gmtp_hal_pkt_make_writable()` (for example `gh->dport = client->port`, `gh->sport = entry->my_port`, `gh->relay = 1`); everything else is described in `struct gmtp_hal_hook_out` and applied by the adapter with `GMTP_HAL_PASS_REWRITTEN` (or `GMTP_HAL_REPEAT`). The audit below classifies every match of

```
grep -nE 'iph->|eth->|skb->dev|NF_(ACCEPT|DROP|STOLEN|REPEAT)' \
  gmtp/common/net/gmtp/gmtp-inter/{input,output}-inter.c
```

in the two files at `1b37d38fa` (`git diff 1b37d38fa 5a471568d --` those two files is empty; `NF_REPEAT` is also a row of `docs/architecture/multi-os-inventory.sh`):

| Today (file:line) | Contract | Covered |
| --- | --- | --- |
| `iph->ttl = 64` + `ip_send_check()` (`input-inter.c:238`, `output-inter.c:42`) | `RW_TTL`, `ttl`; checksum by the adapter | yes |
| `iph->daddr = client->addr` / `entry->channel_addr` + `ip_send_check()` (`input-inter.c:261`, `output-inter.c:191,378`) | `RW_DST_ADDR`, `dst` | yes |
| `iph->saddr = entry->my_addr` + `ip_send_check()` (`output-inter.c:40,300`) | `RW_SRC_ADDR`, `src` | yes |
| `swap(iph->saddr, iph->daddr)` (`output-inter.c:318`) | `RW_SRC_ADDR` and `RW_DST_ADDR` together, `src` := old `dst`, `dst` := old `src` (both are in `hook_meta`) | yes |
| `ether_addr_copy(eth->h_source, eth->h_dest)` (`input-inter.c:241`) | `RW_L2`, `GMTP_HAL_L2_SRC_FROM_DST` | yes |
| `ether_addr_copy(eth->h_dest, entry->request_mac_addr)` (`input-inter.c:482`) | `RW_L2`, `GMTP_HAL_L2_SET_DST` with `l2_dst` and `l2_len` (at most `GMTP_HAL_LLADDR_MAX` = 8). **Yes** when the stored address came from `hook_meta.l2_src` (`input-inter.c:236,468,522,564` store `eth->h_source`). **Otherwise blocked** by the 0.2 iface gap: `request_mac_addr` is also filled from the interface's own address (`skb->dev->dev_addr` at `output-inter.c:37`, locally originated REGISTER) and 0.2 has no operation for that value (#71, #65) | conditional |
| `skb->dev = entry->dev_out` on the hooked packet (`input-inter.c:769` in `PRE_ROUTING`, `output-inter.c:405` in `POST_ROUTING`) | `RW_OIF`, `ifindex_out` (nonzero). On Linux, `PRE_ROUTING` may have the device replaced by routing; honouring that point is an adapter duty for #71 | yes |
| `ether_addr_copy(eth->h_dest, relay->mac_addr)` and `buffered->dev = relay->dev` / `skb->dev` on a copy the relay builds and sends itself (`output-inter.c:179-180,367,408`; the same lines at 165-166 are inside a comment) | `tx()` with `tx_meta.flags = GMTP_HAL_TX_F_L2_DST`, `l2_dst`, `l2_len` and `tx_meta.ifindex` (needs `L2_REUSE`). `output-inter.c:368` writes `skb->dev = relay->dev` on the **hooked** packet while sending `new_skb` (the copy whose `h_dest` was set on line 367); that looks like a typo for `new_skb->dev`. The contract reproduces the **intent** (the device goes on the copy's `tx_meta.ifindex`), not the write to the hooked packet; GMTP-CTO confirms in #71 (section 15.2(c)) | yes (not a hook rewrite; 368 listed once) |
| `gh->dport`, `gh->sport`, `gh->relay` assignments | the core's own bytes after `make_writable()` | yes |
| `return NF_REPEAT` (`output-inter.c:391,410`) | verdict `GMTP_HAL_REPEAT`, rule H6 | yes |
| `NF_ACCEPT`, `NF_DROP`, `NF_STOLEN` | `PASS`, `DROP`, `CONSUMED` | yes |
| `skb_copy()` + new `daddr`/`dport` + send (`input-inter.c:302-356`, `output-inter.c:365-369`) | ordinary `copy()` + `tx()` with `tx_meta.dst` | yes (not a hook rewrite) |
| `entry->my_addr = gmtp_dev_ip(skb->dev)`, `ether_addr_copy(entry->server_mac_addr, skb->dev->dev_addr)` (`input-inter.c:103,234,481`, `output-inter.c:36-37`) | reading an interface address: `iface_addr()` for IP; **no operation for the interface's own link-layer address in 0.2** | IP yes, link-layer no (gap, see section 15.2(c)) |
| `iph->tot_len` (only in comment-disabled code, `output-inter.c:296`) | not a field of `hook_out`: after a change of the packet length (`put`, `trim`) the adapter derives the IP total length (and the UDP length) from the packet handle when it applies the rewrite | yes (rule in the header) |

`NF_REPEAT` needs a note. Both uses in `output-inter.c` return it after changing the relay state or sending a buffered packet, so that the hook runs again on the same packet. Current mainline `nf_hook_slow()` (`net/netfilter/core.c`, read on 2 December 2026, reference 27) has `NF_ACCEPT`, `NF_DROP`, `NF_QUEUE` and `NF_STOLEN` cases and reaches `default: WARN_ON_ONCE(1); return 0;` for `NF_REPEAT`: the stack neither repeats the hook nor frees the packet. The behaviour of the relay on a current kernel is therefore different from what its author intended, and this ADR does not reproduce the bug: `GMTP_HAL_REPEAT` makes the **adapter** call the hook again (after applying `out`, if any rewrite is set), on every port, and the core MUST end each chain with another verdict within `GMTP_HAL_REPEAT_MAX` (16) repetitions (H6). If it does not, the adapter stops looping, reports a contract breach if it can, and continues as `PASS` (the packet is neither dropped nor leaked; this is what the mock does). The drain loop at `output-inter.c:399-411` returns `NF_REPEAT` after every forwarded buffered packet, so the number of repetitions equals the buffer length and is not bounded by 16: under the contract the core drains that queue in an internal loop and uses `REPEAT` only when the hook itself must run again on the same packet (the state-only case at `:391`). `hook_meta` is the snapshot taken at hook entry and is not re-derived after a rewrite or `REPEAT`; the core MUST NOT read `src`, `dst`, `ttl`, `ifindex_out` or L2 fields from it after requesting a rewrite of those fields. Which verdict the relay returned on the kernels that did handle `NF_REPEAT` is for GMTP-CTO to confirm in #71 (section 15.2(c)).

A transport offers rewrites with `GMTP_HAL_TP_CAP_HOOK_REWRITE` and stored-MAC transmits with `GMTP_HAL_TP_CAP_L2_REUSE`. The mock checks both capabilities, and that a rewrite carries only known flags, the right address family, a nonzero `ifindex_out`, a valid `l2_len` that matches `hook_meta.l2_len` for `L2_SET_DST`, a known L2 action, and a link-layer header when it asks for `RW_L2`, and that the rewrite comes with `PASS_REWRITTEN` or `REPEAT` (rule H5). Honouring `RW_OIF` at `PRE_ROUTING` is an adapter duty (#71), not a mock check.

**Hook and packet lifetimes** (header section 14):

| Rule | Meaning |
| --- | --- |
| H1 | `hook_unregister()` is a synchronisation point: when it returns, no call of that `fn`/`arg` is running and none will start. It is `[sleepable]` and never called from a hook. On Linux the adapter makes sure `nf_unregister_net_hook()` waits for running hooks, adding `synchronize_net()` if it does not (verified in #71) |
| H2 | `struct gmtp_hal_hook_meta` is separate from `rx_meta` because a packet in transit has different facts at each point: `src`, `dst` and `ip_proto` are always valid; `ifindex_in` (`PRE_ROUTING`, `LOCAL_IN`), `ifindex_out` (`POST_ROUTING`), `ttl`, encapsulation ports and the presence of a link-layer header are valid only when their `GMTP_HAL_HM_V_*` bit is set; the struct is the snapshot taken at hook entry, is not re-derived after a rewrite or `REPEAT`, and lives only for the call |
| H3 | `pkt` is borrowed (also across `REPEAT`). After `PASS`, `PASS_REWRITTEN` or `DROP` the core keeps no pointer to it and never frees, sends or queues it; to keep data it uses `copy_out()`, `copy()` or `clone()`. To keep the packet itself the hook calls `gmtp_hal_pkt_take()` and MUST return `CONSUMED`; it may send or free the packet before returning |
| H4 | A borrowed packet has no CB (P5); the Linux CB plan is CTO item 15.2(d) |
| H5 | `PASS_REWRITTEN` (and a `REPEAT` that carries a rewrite) needs `HOOK_REWRITE`; a port that cannot modify packets in transit (WFP) clones, rewrites, re-injects and absorbs. Hook-point applicability (`RW_L2` needs `HM_V_L2`; `RW_OIF` is reliable at `POST_ROUTING`/`LOCAL_OUT` on Linux) is an adapter duty (#71) |
| H6 | `REPEAT` calls the same hook again with the same, still borrowed, packet and the same `hook_meta` (after applying `out`); the hook MUST return another verdict within `GMTP_HAL_REPEAT_MAX` repetitions. At the limit the adapter stops, reports H6 if it can, and continues as `PASS`. The core drains a buffer in an internal loop rather than one `REPEAT` per queued packet |

Relay output today writes Ethernet addresses copied from the received frame (`gmtp-inter/build.c`, directions FORWARD, BACKWARD and LOCAL). The core MUST NOT build link-layer or IP headers. It passes `tx_meta.dir` and `tx_meta.ref_pkt`, and a transport with `L2_REUSE` reproduces today's behaviour bit for bit; other transports route normally. `NONLOCAL_SRC` covers relays that keep the server's source address (`sysctl_ip_nonlocal_bind` in `ipv4.c`).

### 6.13 Socket upcalls

`struct gmtp_hal_sock_ops` (`enter`, `exit`, `deliver`, `readable`, `writable`, `state_change`, `error`) is how the core talks to the OS socket object. Connection state (sequence numbers, MCC/UCC state, role, flowname) moves into a core `struct gmtp_conn`; the OS object wraps it: `struct gmtp_sock` keeps `inet_connection_sock` first on Linux (request socks, hashing, time-wait stay Linux glue), a WSK socket context on Windows, a libgmtp handle in user space, a `net_context` or offloaded socket on Zephyr. Core states get their own enum, `enum gmtp_hal_sock_state` (`CLOSED`, `LISTEN`, `REQUESTING`, `REQUEST_RECV`, `OPEN`, `ACTIVE_CLOSEREQ`, `PASSIVE_CLOSE`, `CLOSING`, `TIME_WAIT`, `DELEGATED`: the set of `enum gmtp_state` in `linux/patches/host-linux-net-next-latest/include/linux/gmtp.h` without the kernel-internal `GMTP_NEW_SYN_RECV`), which `state_change()` carries. The Linux adapter maps them to the TCP-state values that `enum gmtp_state` uses today, so `/proc` and `ss` output does not change. Every `sock_ops` member is `[atomic]`; `error()` carries a negative `enum gmtp_err`.

### 6.14 Reference mock

`hal/mock/gmtp_hal_mock.{h,c}` implements the whole contract in hosted C11, single-threaded and deterministic: a virtual clock (`gmtp_mock_advance_ns` fires timers in expiry order and never early), a malloc-backed allocator with leak accounting and failure injection, a seeded RNG, contiguous packets with refcounted clones, one transport that captures TX and runs hooks, and counting socket upcalls. It also **checks the contract** and counts violations (the list in `gmtp_hal_mock.h` is this one):

| Check | What the mock flags |
| --- | --- |
| Context | a `[sleepable]` call (`alloc`/`cache_alloc` with `MAY_SLEEP`, `cache_create`/`destroy`, `timer_cancel_sync`, `work_cancel_sync`, `node_id`, `mcast_join`/`leave`, `hook_register`/`unregister`) while a HAL lock is held (L2) or in `[atomic]` context: inside a timer callback, inside a hook, or between `gmtp_mock_enter_atomic()` and `gmtp_mock_exit_atomic()` |
| T4, T6, W2 | `timer_cancel_sync` from the timer's own callback; a second `timer_init`/`work_init` of a live object (rejected with `GMTP_EINVAL`); `work_cancel_sync` from the work's own callback |
| L1, L3, S1, S3 | recursive lock, unlock of a lock not held; `enter()` under a global lock; nested `enter()`; upcalls outside `enter()`/`exit()` or under a lock |
| P3, P4 | writes to a shared buffer; `push`/`put` overruns return `NULL` |
| Destroy and misuse | `timer_arm` on an uninitialised timer; `timer_destroy` of a pending timer or from its own callback; `work_destroy` of queued work or from its own callback; `cache_destroy` with live objects; `lock` of an uninitialised lock, `destroy` of a held lock; `gmtp_hal_free` of memory that did not come from `gmtp_hal_alloc`; `state_change` with a value outside `enum gmtp_hal_sock_state`; `error` with a non-error value; `div64` by zero; `pkt_csum` out of bounds |
| P5, H1, H3 | CB, `free`, `tx` or `deliver` of a borrowed packet without `take()`; `CONSUMED` without `take()` or `take()` with another verdict (and `take()` outside a hook); any HAL call on a packet after the hook returned it to the stack; `hook_unregister` from a hook; an unknown verdict |
| tx | `TX_F_L2_DST` with a bad address length; a `dir` other than `ROUTE` without `ref_pkt` |
| H5, H6 | a rewrite with an unknown flag, without `PASS_REWRITTEN`/`REPEAT`, with an address of another family (`dst` or `src`), `L2` without a link-layer header or with an unknown action, `L2_SET_DST` with a bad length, `RW_OIF` with ifindex 0, `RW_ENCAP_DPORT` on a non-UDP packet; more than `GMTP_HAL_REPEAT_MAX` repetitions |

The mock also saturates `timer_arm(UINT64_MAX)` and returns `NULL` from `pkt_alloc(SIZE_MAX, 2)`. Core unit tests (#67) SHOULD end with `gmtp_mock_violations() == 0` and `gmtp_mock_live_allocs() == 0`. `tests/unit/hal/test_hal_mock.c` is the executable reading of this section: it calls every function of `gmtp_hal.h` and `gmtp_hal_mock.h`, covers every rewrite of the audit in section 6.12 and has a negative test for each check above. `tests/unit/hal/mutation-check.sh` (`make -C hal mutation`, not part of `check`) proves the last claim mechanically: it removes each of the 54 single-line `violation()` statements of the mock in turn and fails if the test still passes (0 of 54 survive with GCC and Clang). It mutates the `violation()` calls only, not arithmetic such as the checksum carry. `make -C hal test` builds and runs it with ASan and UBSan once per compiler (passes with GCC 14.2 and Clang 19.1 on the box used for this ADR). Limitation: the mock packet is always contiguous, so P1/P2 movement is exercised only by real adapters and by the fuzzers of #67.

### 6.15 Per-port mapping (candidates, validated by each port issue)

| Contract | Linux kernel / RT (#71, #73) | POSIX user space (#64, #72, #86, #91, #96) | Windows user (#76, #77) | Windows kernel (#78 to #81) | FreeBSD KLD (#97, #98) | Zephyr (#102) | lwIP-class stacks (#106 to #109) | Browser WASM (#115, #119) |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| clock | `ktime_get_ns` | `clock_gettime(CLOCK_MONOTONIC)` | `QueryPerformanceCounter` | `KeQueryInterruptTimePrecise` | `nanouptime(9)` | `k_uptime_ticks` | `sys_now` (ms) | `performance.now()` (JS import) |
| timers | `timer_list` | event-loop timer heap | thread-pool timers | `KTIMER` + `KDPC` | `callout(9)` | `k_timer` | `sys_timeout` | `setTimeout` (JS import) |
| alloc / cache | `kmalloc` / `kmem_cache` | `malloc` | `HeapAlloc` | `ExAllocatePool2` / lookaside | `malloc(9)` / `uma(9)` | `k_heap` / `k_mem_slab` | `mem_malloc` / `memp` | allocator in linear memory |
| lock | `spin_lock_bh` | `pthread_mutex` | `SRWLOCK` | `KSPIN_LOCK` | `mtx(9)` | `k_spinlock` | `SYS_ARCH_PROTECT` or no-op | no-op (one event loop) |
| work | workqueue | worker thread | thread pool | `IoQueueWorkItem` | `taskqueue(9)` | `k_work` | tcpip thread callback | task queued on the event loop |
| RNG | `get_random_bytes` | `getrandom` / `arc4random` | `BCryptGenRandom` | `BCryptGenRandom` | `arc4random(9)` | `sys_csrand_get` | port RNG | `crypto.getRandomValues()` |
| packet | `sk_buff` | flat buffer | flat buffer | `NET_BUFFER_LIST` | `mbuf` | `net_pkt` | `pbuf` | flat buffer in linear memory |
| transport | IP 100/254 + netfilter | UDP (raw IP where allowed) | UDP; raw IP as administrator | WSK; WFP hooks | `protosw` + `pfil` | socket backend / UDP | RAW API (IP 100) / UDP | `TP_DATAGRAM` to a gateway (#116 to #118); UDP through Direct Sockets in an Isolated Web App (#119) |

The names in this table are candidates. Each port issue confirms them against the OS documentation and records the result in `docs/platforms/<os>.md`.

## 7. What the core exports to adapters (informative; defined by #61)

The core API is #61's to define. To keep the contract coherent it will have this shape (names provisional):

1. Instance: `gmtp_core_create(cfg, transports[], &core)` / `gmtp_core_destroy(core)`; checks `gmtp_hal_version()`.
2. Input: `gmtp_core_input(core, tp, pkt, rx_meta)` from the adapter's receive path (`gmtp_v4_rcv` today); the core parses with `contig()`, demultiplexes and either consumes or frees the packet.
3. Hooks: `gmtp_core_relay_hook(arg, point, pkt, hook_meta, hook_out)` is the `gmtp_hal_hook_fn` the relay registers (replaces `hook_func_pre_routing` and the other three); it follows H1 to H6 and returns `GMTP_HAL_PASS_REWRITTEN` or `GMTP_HAL_REPEAT` where the relay rewrites or repeats today (section 6.12).
4. Connections: `gmtp_conn_create(core, sk, sock_ops, &conn)`, `connect`, `listen`, `accept`, `send(pkt)`, `close`, `setopt/getopt` with the existing `GMTP_SOCKOPT_*` codes.
5. Timers and work belong to the core and are armed by it; adapters never call core timer functions directly.

## 8. Threading, locking and timer model

1. **Per-connection serialization (S1).** Every core entry for one connection runs between `sock_ops.enter()` and `exit()`. Linux: the socket lock (`bh_lock_sock` in `[atomic]` paths, `lock_sock` in process context, as today). User space: one event loop per connection group, or a mutex. Single-threaded RTOS: no-op.
2. **Core-global tables.** Relay table, client/reporter tables and the multicast address allocator each have one `gmtp_hal_lock_t` inside the instance. Lock ranks, lowest first: (1) relay table, (2) client/reporter table, (3) multicast address allocator. A thread holding rank *n* takes only ranks greater than *n*.
3. **Order across layers (L3).** Connection (`enter`) -> core-global locks by rank -> adapter-internal locks. Never `enter()` a connection while holding a core-global lock; never call a socket upcall under a core-global lock (L2, S3).
4. **Timers.** Callbacks are `[atomic]`, never concurrent with themselves (T1), and enter their connection like any other entry. On `GMTP_EBUSY` they re-arm for 50 ms (today's `HZ / 20`). Teardown order: stop input, `cancel_sync` every timer outside any lock, `cancel_sync` work, then free.
5. **PREEMPT_RT (#73).** No `raw_spinlock`, no `preempt_disable`, no IRQ disabling is introduced; the core's critical sections are short and contain no sleeping call, so sleeping spinlocks are safe. Validation (lockdep with `CONFIG_PROVE_LOCKING`, latency CI) is #73's job.
6. **Multi-core user space.** The event loop of libgmtp (#64) MAY shard connections across threads; the contract does not change, because S1 holds per connection and global tables are locked.

## 9. CI guard rules

`tests/ci/check-core-hygiene.sh` (POSIX `sh`, `grep -E`, `awk`, `sed`; no GNU-only options; `shellcheck` clean) implements these rules over `core/` and `transport/`, and R2, R5 and R6 over `hal/`. It strips comments and string literals before matching identifiers, handles paths with spaces, skips directories that do not exist yet, exits 1 on a violation and 2 on a usage or tool error (a root argument that is not a directory, a missing compiler or `nm`, `HYGIENE_M32=1` with a compiler that rejects `-m32`). The repository root is the optional positional argument `[repo-root]`; there is no `--root` option:

| Rule | Check |
| --- | --- |
| R1 | Sub-rules, each with a fixture: no `#include <...>` (`R1-include-angle`), no `#include_next` (`-next`), no macro include (`-macro`), no absolute include path (`-abs`), no `..` component in a quoted include path (`-dotdot`), no include of `os/`, `lib/`, `relayd/`, `gst/` (`-os`; `core/` also not `transport/`), no include through an OS directory name such as `linux/` or `sys/` (`-osdir`), no C-library header by name (`-libc`), and a quoted include must resolve (includer's directory, `core/include`, `hal/include`, repository root, `tests/ci`, in the compiler's order) inside the includer's own tree (`-tree`): `core/` files in `core/` or `hal/include`; `transport/` files in `transport/`, `core/include` or `hal/include` |
| R2 | `gmtp_hal.h` includes only `<stdbool.h> <stddef.h> <stdint.h> <string.h>`, `<linux/{types,stddef,string}.h>` and `GMTP_HAL_ENV_HEADER`; the rule fails if the header is missing |
| R3 | No OS, kernel or libc identifiers in `core/` (`sk_buff`, `sock`, `spinlock_t`, `spin_lock*`, `rcu_*`, `jiffies`, `HZ`, `GFP_*`, `kmalloc`, `kfree`, `kmem_cache*`, `printk`, `pr_*`, `nf_*`, `NF_*`, `ktime_*`, `timer_list`, `mod_timer`, `malloc`, `calloc`, `realloc`, `free`, `printf`, `errno`, `sockaddr*`, `__be*`, `__le*`, `__u*`, `u8..u64`, `s8..s64`, `EXPORT_SYMBOL*`, `MODULE_*`, `float`, `double`, `_Atomic`, `setjmp`, `longjmp`, among others); names used as struct members (after `.` or `->`) or as function-pointer members are not flagged |
| R4 | No bitfields and no `__packed` / `packed` attribute / `#pragma pack` in `core/` |
| R5 | Every file in `core/`, `transport/` and `hal/` has an SPDX line in its first two lines |
| R6 | Header guards are `GMTP_<NAME>_H`, and the `#define` matches the `#ifndef` |
| R7 | No IP protocol number 100 or 254 (decimal or hex) in a `#define`, comparison, assignment or `IPPROTO_*` form outside `core/include/gmtp/proto.h` |
| R8 | Every `.c` file and every header (through a one-line wrapper) compiles with `-std=c11 -ffreestanding -nostdinc -fno-pic -fno-pie -Wall -Wextra -Wvla -Werror -pedantic` against `tests/ci/env_stub.h`, and again with `-m32` when the compiler accepts it (`HYGIENE_M32=auto`, the default; `0` skips it, `1` makes a compiler without `-m32` an error). The `-m32` pass is what makes a 64-bit division by a variable visible (it calls `__udivdi3` or `__divdi3`; x86-64 divides inline) |
| R9 | `nm -P` on the objects of R8 (both passes): every defined external symbol starts with `gmtp_` (`R9-symbols`); no object defines writable data, that is a symbol of `nm` type `b`, `B`, `d`, `D`, `c`, `C`, `s`, `S`, `g` or `G`, so no global or static mutable state (`R9-data`; `const` tables are `r`/`R`, which is why R8 uses `-fno-pic -fno-pie`: with PIE a const table of pointers lands in `.data.rel.ro`); every undefined symbol is a `gmtp_hal_*` function, a symbol defined by another portable object, or `memcpy`, `memmove`, `memset`, `memcmp` (the functions a freestanding C compiler may emit, GCC manual) (`R9-symbols`) |

`tests/ci/hygiene-selftest.sh` runs the script on fixture trees under `tests/ci/fixtures/hygiene/`: `bad/` must produce exactly the violations listed in `bad.expected` (each rule and sub-rule at least once, and the self-test fails if a rule ID has no case), `bad-hal/` the ones in `bad-hal.expected`, `bad-m32/` (a 64-bit division that needs `__udivdi3`) the one in `bad-m32.expected` (run only when the compiler accepts `-m32`, otherwise reported as SKIPPED), `good/` (a path with a space, a member named `free`, a function-pointer member, a const table of function pointers) must pass, a tree without the HAL header must fail R2, and a bad root must exit 2. `make -C hal check` runs the header compiles, the mock tests, the script on the repository and the self-test, each with GCC and Clang. These checks **will run on every PR once #68 lands**, together with each `core/include/gmtp/*.h` compiled standalone, MSVC `/std:c11 /W4 /WX` and 32-bit and big-endian builds (#67).

**What remains manual review.** The script does not check, and reviewers of `core/` PRs MUST look for: recursion (no rule of section 5 forbids it, but kernel stack sizes make it a review concern; `-Wstack-usage` or `-fcallgraph-info` could check it later); floating-point arithmetic and literals (D3 forbids floating point; R3 flags only the keywords `float` and `double`, not a literal such as `1.5` or a `long double` cast; on x86-64 it compiles without any undefined symbol); unbounded loops and allocation; mutable state reached through a pointer handed to the core (D2 forbids global state; R9-data finds only data the core itself defines); 64-bit `/` (D3) on a host whose compiler lacks `-m32` (the self-test prints SKIPPED there, and the CI job of #68 MUST use a runner that has it); and everything that needs a real kernel or MSVC (sections 6.1 and 15 item 6).

## 10. Mapping of the existing code

Nothing moves in this PR. Migration rules:

1. A part moves only in its own migration PR, which keeps the host and NUSE kernel builds green, adds golden vectors before the change (#67) and passes them after.
2. While a part is being migrated, the kernel consumes the new file from `core/` through `gmtp.sh` symlinks (section 4.3). There is never a second copy of the same logic.
3. `gmtp/`, `app/`, `linux/`, `site/` are not renamed. When a file is emptied by migration, its removal is part of the migration PR that empties it.

| Today | Destination | Notes |
| --- | --- | --- |
| `linux/patches/*/include/uapi/linux/gmtp.h` (packet types, codes, sockopt codes, sizes) | `core/include/gmtp/wire.h` + `proto.h`; uapi header becomes a thin Linux view | wire structs replaced by codec functions (D8) |
| `include/linux/gmtp.h` (`gmtp_sock`, `gmtp_request_sock`, MCC history types) | split: protocol fields to `core/fsm` `struct gmtp_conn`; `inet_connection_sock` wrapper stays in `os/linux/kernel` | |
| `common/.../input.c` | `core/fsm` (state machine, `gmtp_check_packet` bounds checks, seqno) + `os/linux/kernel` (`conn_request`, `bh_unlock_sock`, multicast join call) | multicast join becomes deferred work + `mcast_join` |
| `common/.../output.c` | `core/fsm` + `core/wire` (packet builders), `os/linux/kernel` (`ip_queue_xmit`, `sk_wq`, `lock_sock` wait) | |
| `common/.../timer.c` | `core/fsm` timer logic; `inet_csk` timer plumbing stays Linux | S2 reproduces `sock_owned_by_user` retry |
| `common/.../minisocks.c`, `gmtp_hashtables.{c,h}` | `os/linux/kernel` (request socks, time-wait, inet hashing) | Linux socket machinery |
| `common/.../sockopt.c` | option semantics to `core/`; `copy_from_user` and `SOL_GMTP` plumbing stay Linux | |
| `common/.../mcc/*` | `core/cc/mcc` | `kmem_cache` -> HAL caches; `div64_u64` -> `gmtp_hal_div64_u64`; `ktime_get_real` -> monotonic |
| `common/.../gmtp-inter/{ucc.c,mcc-inter.c,relay.c,hash-inter.c}` | `core/cc/ucc`, `core/relay` | timers -> HAL timers |
| `common/.../gmtp-inter/{input-inter.c,output-inter.c}` | `core/relay` decisions + `os/linux/kernel` IP and link-layer rewrite (`ip_send_check`) | in-place TTL, `saddr`, `daddr`, `h_source`, `h_dest` and `skb->dev` changes become GMTP-byte writes after `make_writable()` plus `GMTP_HAL_PASS_REWRITTEN` with `hook_out`, `NF_REPEAT` becomes `GMTP_HAL_REPEAT` (audit table in section 6.12); `skb_copy()` + send becomes `copy()` + `tx()`; the interface's own link-layer address is not covered in 0.2 |
| `common/.../gmtp-inter/build.c` | packet-building logic to `core/relay`; Ethernet/IP header construction and `dev_queue_xmit` to `os/linux/kernel` (L2_REUSE transport) | |
| `common/.../gmtp-inter/gmtp-inter.c` (netfilter registration, module init) | `os/linux/kernel`; hook bodies become `gmtp_core_relay_hook` | |
| `common/.../hash/*` (client/relay/server tables) | `core/relay` / `core/util` | `spin_lock_bh` -> HAL lock (rank 2) |
| `common/.../gmtp_compat.h` | `os/linux/kernel` | Linux-version shims |
| `host/` and `ns3/` `ipv4.c`, `proto.c`, `gmtp.h` | `os/linux/kernel` (registration, routing, `secure_gmtp_sequence_number`, relay id, `/proc`); flowname helpers to `core/util` | relay id -> `gmtp_hal_node_id` (#14) |
| `app/include/gmtp.h`, `app/gstreamer/gst-plugin-gmtp` | stay; plugin moves to `gst/gst-gmtp` in #66 | |

## 11. Wire format and IP protocol number

1. The wire codec in `core/wire` encodes and decodes with explicit byte offsets, shifts and masks into plain structs that never touch the wire. It does not use `__packed`, bitfields or `memcpy` of structs (R4).
2. The **canonical** fixed header is 36 bytes, as compiled and emitted today (section 1.3): Profile 1 of the GMTP-over-UDP spec (PR #125, section 5.2) writes down its octets, and #24 fixes the uapi diagram. Until both land, golden vectors captured from the current kernel on x86-64 GCC (#67) are the reference; the 32-byte layout of `app/web/src/gmtp-wire.mjs` is not. The codec MUST reproduce them on every compiler and on big-endian targets.
3. IANA's protocol-numbers registry (updated 2026-03-09, checked 2 December 2026) lists **100, keyword `GMTP`, description `GMTP`, reference `[RXB5]`**. Value 254 is "Use for experimentation and testing" (RFC 3692). The default number is **100**; **254** stays selectable for ns-3 and thesis reproducibility (#59). 100 and 254 peers do not interoperate at the IP layer; GMTP over UDP (#62) is independent of either number.
4. The number is a parameter of a `GMTP_HAL_TP_IP_RAW` transport instance (Linux compile-time Kconfig option `GMTP_IPPROTO_EXPERIMENTAL`, which sets `GMTP_IPPROTO` to 254 instead of the default 100, not a module or sysctl option; Windows raw-socket option, lwIP RAW PCB, FreeBSD `protosw`). The core never hard-codes it (R7); its single definition is `core/include/gmtp/proto.h` (#59).

## 12. Licence (decision pending: `needs-decision`)

1. **Default until Leandro decides #92: `GPL-2.0-only`** for `core/`, `hal/`, `transport/` and `lib/`, the same as the kernel code under `gmtp/` (root `LICENSE`, section 1). The files this ADR adds under `hal/` and `tests/` carry `SPDX-License-Identifier: GPL-2.0-only`.
2. As #60 requires, **no file is added under `core/` before Leandro's licence decision is recorded on #60** and the `needs-decision` label is removed. This PR adds none.
3. Facts #92 must weigh (from the repository): the root `LICENSE` makes kernel code `GPL-2.0-only` and user-space code (`app/`, including the GStreamer plugin) `AGPL-3.0-only`; several kernel files say `GPL-2.0-or-later` (`input.c`, `output.c`, `timer.c`, `minisocks.c`, `sockopt.c`, `mcc.h`, host `ipv4.c` and `proto.c`); the TFRC-derived MCC files keep "version 2 of the License, or (at your option) any later version" with University of Waikato, University of Aberdeen, Ian McDonald and Arnaldo Carvalho de Melo copyrights, plus "Copyright (c) 2003 Nils-Erik Mattsson, Joacim Haggmark, Magnus Erixzon" for code "from Lulea University" (`mcc/mcc_proto.h:8`, `mcc/packet_history.{c,h}`, `mcc/mcc_equation.c`) and "Copyright (c) 2015 Federal University of Alagoas, Maceió, Brazil" (`mcc/mcc_proto.h:11`, `mcc/loss_interval.c:8` and other MCC files); `hash/hash.h` and `hash.h` say "Copyright (c) 2015 Wendell Silva Soares" under `GPL-2.0-only`; the licensing analysis of #92 (`docs/decisions/licensing.md`, PR #124, merged into `main` as `6c120467a`) lists the same holders; `app/include/gmtp.h` carries `GPL-2.0-or-later` although `LICENSE` lists `app/include/` under AGPL-3.0-only.
4. Consequence for #64 and #66 **[assessment, not legal advice]**: the FSF states that "GPLv2 is, by itself, not compatible with GPLv3", and the AGPL is GPLv3-family. A `GPL-2.0-only` core linked into an `AGPL-3.0-only` user-space library or plugin is therefore a combination #92 must resolve before `lib/libgmtp` or `gst/gst-gmtp` link the core. The browser track raises the same question: #115 compiles the core to WebAssembly and loads it from the `AGPL-3.0-only` code in `app/web/` (PR #122). Options include relicensing the core to `GPL-2.0-or-later` where every copyright holder allows it, or a different licence for `lib/`. No legal conclusion is final without a lawyer's review (#92).

## 13. Consequences

Positive:

1. Protocol logic, congestion control, relay decisions and the wire codec exist once and are tested once on every compiler (#67).
2. A new OS adds one folder and one HAL implementation; it does not need to understand Linux socket internals.
3. User-space and kernel ports share behaviour, which allows interop tests across them (#68).

Negative and risks:

| Risk | Effect | Mitigation |
| --- | --- | --- |
| Extraction breaks bit-for-bit behaviour of the thesis code | invalid comparisons with published results | golden vectors first; file-by-file migration; both kernels green per PR (#61, #71) |
| Indirection cost on the kernel hot path | throughput loss | link-time HAL functions (no indirect calls) except one transport call per packet; measure in #71 **[assessment: small]** |
| Opaque storage too small on some kernel config (lockdep, RT) | build failure | compile-time asserts in every adapter; `-D` override |
| `sk_buff` semantics leak into the contract | other ports become awkward | contract written against six buffer models (section 6.10); P1 to P5 are the common subset |
| Linux socket machinery (`inet_csk`, request socks, time-wait) stays Linux-only | other ports re-implement listen/accept and time-wait in the core | the core FSM owns connection states (section 6.13); the Linux adapter maps to `inet_csk` |
| Licence combination unresolved | `lib/` and `gst/` cannot link the core | #92 before #64 links the core |

Effort and risk per layer **[assessment]**: contract and mock (this PR): Low effort, Low risk. Core extraction (#61): High effort, Medium risk (behaviour parity). Linux adapter (#71): Medium effort, Medium risk. User-space backends (#64): Medium effort, Low risk. Windows kernel, FreeBSD KLD, GKI and RTOS adapters: Medium to High effort each, risk set by each OS (signing, KMI lists, memory budget), as in the OS-support study.

## 14. Program cross-reference

Every program issue links the sections it implements:

| Issues | ADR sections |
| --- | --- |
| #59 IANA protocol 100 | 11, 9 (R7) |
| #61 core extraction | 4, 5, 6, 7, 10, 11 |
| #62 GMTP over UDP | 4.1 (`transport/udp`), 6.10 (checksums), 6.12, 11 |
| #63 IPv6 | 6.11, 6.12 (`TP_CAP_IPV6`) |
| #64 libgmtp | 4.1-4.2 (`lib/libgmtp/backends`), 6, 8.6 |
| #65 relayd and gateway | 4.1, 6.12 (two transports, hooks optional), 7 |
| #66 GStreamer plugin | 4.1 (`gst/gst-gmtp`), 12.4 |
| #67 core tests | 6.14, 9, 11.2 |
| #68 CI matrix | 9, 6.1 |
| #69 docs framework | 4.1 (`docs/platforms`), 4.2 item 6, 6.15 |
| #70 release engineering | 5.6, 12 |
| #71, #72, #73, #74, #75 Linux, PREEMPT_RT | 4.3, 6.7, 6.15, 8, 10 |
| #76, #77, #78, #79, #80, #81, #82, #83, #84, #85 Windows | 4.1 (`os/windows/*`), 6.1 (`GMTP_HAL_ENV_HEADER`), 6.10, 6.12 (WFP verdicts), 6.15 |
| #86, #87, #88, #89, #90 Android | 4.1 (`os/android/*`), 6.15 (POSIX; GKI reuses the Linux adapter) |
| #91, #93, #94, #95 Apple | 4.1 (`os/apple/*`), 6.15 (POSIX), 12.4 |
| #92 licensing | 12 |
| #96, #97, #98, #99, #100, #101 FreeBSD | 4.1 (`os/freebsd/*`), 6.1, 6.10, 6.12 (`pfil` verdicts), 6.15 |
| #102, #103, #104, #105 Zephyr | 4.1 (`os/zephyr/*`), 5.4 item 3, 6.3, 6.15 |
| #106 to #112 NuttX, RIOT, lwIP, FreeRTOS+TCP | 4.1 (`os/embedded/*`), 5.4 item 3, 6.15 |
| #113 website | none (`site/` untouched by this ADR) |
| #114 browser epic | 1.4, 4.1 (`os/web`), 6.15, 12.4 |
| #115 WASM core | 1.3 item 5, 4.1 (`os/web/wasm`), 6.1, 6.15, 11.2, 12.4 |
| #116, #117, #118 WebTransport, WebRTC DataChannel, WebSocket gateways | 6.12 (`GMTP_HAL_TP_DATAGRAM`), 6.15 |
| #119 Direct Sockets in an Isolated Web App | 6.12 (`TP_UDP`, `TP_CAP_MCAST`), 6.15 |
| #120 GStreamer ingest proxy, #121 browser player demo | 4.1 (`app/` unchanged); no HAL impact |

## 15. Open points for GMTP-CTO and GMTP-REV

1. **Licence (blocking for `core/`).** Leandro's decision on #92 must be recorded on #60 before #61 adds a file under `core/`; until then the default is `GPL-2.0-only` (section 12).
2. **Feasibility review (GMTP-CTO).** Confirm on the two kernels: (a) 128-byte opaque storage fits `timer_list` and `spinlock_t` with lockdep and on PREEMPT_RT, (b) the `enter()`/`EBUSY` model covers every `sock_owned_by_user` path in `ipv4.c`, (c) the `L2_REUSE` transport can reproduce `gmtp-inter/build.c` output byte for byte, and `hook_out` covers the in-place changes of `gmtp-inter/{input,output}-inter.c` as in the section 6.12 audit table (TTL, `saddr`, `daddr`, `dport`, `h_source`, `h_dest` := a MAC that came from `hook_meta.l2_src`, `skb->dev` at `input-inter.c:769` and `output-inter.c:405`, and the repeat verdict), and **does not cover** reading the interface's own link-layer address (`skb->dev->dev_addr`, `input-inter.c:481`, `output-inter.c:37`, which also fills `request_mac_addr` used at `input-inter.c:482`; an `iface_lladdr()` operation is left to #71 and #65), the contents of `hook_meta.l2_src` on non-Ethernet links, honouring `RW_OIF` at `PRE_ROUTING` after routing, or what the kernels that handled `NF_REPEAT` did with it (today's mainline does not, section 6.12). Also confirm `output-inter.c:368`: it writes `skb->dev` on the hooked packet while sending the copy `new_skb` whose `h_dest` was set on line 367; this ADR reproduces the intent (`tx_meta.ifindex` on the copy) and leaves the typo for #71; (d) where the Linux adapter keeps the 32-byte core CB (P5, H4): today `GMTP_SKB_CB` overlays the IP control block at `skb->cb[0]` and is written inside a hook (`GMTP_SKB_CB(skb)->jumped = 1` at `gmtp-inter/input-inter.c:263`, before `NF_ACCEPT`), while `IPCB(skb)` is still in use by the IP layer.
3. **Header layout (#24).** The 36-byte layout with `sport` at offset 6 (Profile 1 of PR #125) is the canonical one until #24 fixes it; any change is a wire change. `app/web/src/gmtp-wire.mjs` encodes a different, 32-byte layout (section 1.3 item 5); proposed follow-up issue (not created, needs Leandro's approval): "Browser codec gmtp-wire.mjs must encode the kernel's 36-byte Profile 1 header (#24, #115)", acceptance: byte equality with the #67 golden vectors and with `tests/vectors/gmtp-over-udp/vectors.json` of PR #125.
4. **Test numbering.** `app/tests/gmtp_hdr_test.c` uses packet-type numbers that differ from the uapi enum (section 1.3 item 4); #67 should not reuse them.
5. **Clock change.** Moving MCC/relay local intervals from `ktime_get_real` to the monotonic clock is intended (section 6.4); REV should confirm that no published result depends on wall-clock jumps.
6. **MSVC.** The header has not been compiled with real MSVC yet; #68 adds that job.

## References

1. GMTP repository, `leandromsales/gmtp` at `5a471568d` (C sources identical to `1b37d38fa` except PR #130, protocol 100): `gmtp/AGENTS.md`, `linux/AGENTS.md`, `linux/patches/README.md`, `linux/patches/host-linux-net-next-latest/{registration.diff,include/linux/gmtp.h,include/uapi/linux/gmtp.h}`, `gmtp/common/net/gmtp/**`, `gmtp/host/net/gmtp/{gmtp.h,ipv4.c,proto.c}`, `app/include/gmtp.h`, `app/tests/gmtp_hdr_test.c`, `app/web/src/gmtp-wire.mjs`, `docs/web-browser-gmtp.md`, `LICENSE`.
2. GMTP-CRO, "GMTP operating-system support study", `cro/reports/os-support-study.md` in `leandromsales/bot-gmtp`, commit `a41f7b5`.
3. Program issues #14, #23, #24, #58 to #121 in `leandromsales/gmtp`; PR #122 (browser track, merged); PR #124 (licensing analysis for #92, `docs/decisions/licensing.md`, merged as `6c120467a`); PR #125 (GMTP over UDP spec for #62, head `579adf382`, open at the time of writing).
4. ISO/IEC JTC1/SC22/WG14, N1570 (C11 committee draft), section 4 paragraph 6, freestanding headers: https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1570.pdf
5. Microsoft, "/std (Specify Language Standard Version)": `/std:c11` from Visual Studio 2019 16.8; no conforming atomics or threads; no VLA support planned: https://learn.microsoft.com/en-us/cpp/build/reference/std-specify-language-standard-version
6. GCC manual, "Language Standards Supported by GCC" (freestanding environment must provide `memcpy`, `memmove`, `memset`, `memcmp`): https://gcc.gnu.org/onlinedocs/gcc/Standards.html
7. Linux kernel documentation, "Deprecated Interfaces, Language Features, Attributes, and Conventions" (VLAs): https://docs.kernel.org/process/deprecated.html
8. Linux kernel top-level `Makefile` (`NOSTDINC_FLAGS += -nostdinc`): https://raw.githubusercontent.com/torvalds/linux/master/Makefile
9. Linux kernel documentation, "Lock types and their rules": https://docs.kernel.org/locking/locktypes.html
10. Linux kernel documentation, "struct sk_buff": https://docs.kernel.org/networking/skbuff.html
11. Linux kernel documentation, "Memory Allocation Guide": https://www.kernel.org/doc/html/latest/core-api/memory-allocation.html
12. FreeBSD manual pages `mbuf(9)`, `pfil(9)`, `uma(9)`, `callout(9)`: https://man.freebsd.org/cgi/man.cgi?query=mbuf&sektion=9, https://man.freebsd.org/cgi/man.cgi?query=pfil&sektion=9, https://man.freebsd.org/cgi/man.cgi?query=uma&sektion=9, https://man.freebsd.org/cgi/man.cgi?query=callout&sektion=9; `pfil_return_t` values in `sys/net/pfil.h` of `freebsd/freebsd-src`.
13. Microsoft, "NET_BUFFER architecture": https://learn.microsoft.com/en-us/windows-hardware/drivers/network/net-buffer-architecture
14. Microsoft, "Winsock Kernel overview": https://learn.microsoft.com/en-us/windows-hardware/drivers/network/winsock-kernel-overview
15. Microsoft, "FWPS_CLASSIFY_OUT0" (`FWPS_CLASSIFY_OUT_FLAG_ABSORB`): https://learn.microsoft.com/en-us/windows/win32/api/fwpstypes/ns-fwpstypes-fwps_classify_out0 and "Types of Callouts": https://learn.microsoft.com/en-us/windows-hardware/drivers/network/types-of-callouts
16. Microsoft, "ExInitializeLookasideListEx": https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/nf-wdm-exinitializelookasidelistex
17. Zephyr Project, "Network Packet" (`net_pkt`): https://docs.zephyrproject.org/latest/connectivity/networking/api/net_pkt.html; "Memory Slabs": https://docs.zephyrproject.org/latest/kernel/memory_management/slabs.html; "Timers": https://docs.zephyrproject.org/latest/kernel/services/timing/timers.html
18. lwIP 2.1, "pbuf": https://www.nongnu.org/lwip/2_1_x/group__pbuf.html and `src/include/lwip/pbuf.h` on branch `STABLE-2_1_x` of `lwip-tcpip/lwip`
19. MsQuic, `src/platform/` (per-OS platform and datapath files) and `docs/Platforms.md`: https://github.com/microsoft/msquic/tree/main/src/platform, https://raw.githubusercontent.com/microsoft/msquic/main/docs/Platforms.md
20. IANA, "Assigned Internet Protocol Numbers" (value 100 = GMTP, `[RXB5]`; registry updated 2026-03-09): https://www.iana.org/assignments/protocol-numbers/protocol-numbers.xml
21. RFC 3692, "Assigning Experimental and Testing Numbers Considered Useful": https://www.rfc-editor.org/rfc/rfc3692
22. RFC 1071, "Computing the Internet Checksum": https://www.rfc-editor.org/rfc/rfc1071
23. RFC 6773, "DCCP-UDP": https://www.rfc-editor.org/rfc/rfc6773
24. RFC 2119, "Key words for use in RFCs to Indicate Requirement Levels": https://www.rfc-editor.org/rfc/rfc2119
25. Free Software Foundation, "Various Licenses and Comments about Them" (GPLv2 and GPLv3 compatibility): https://www.gnu.org/licenses/license-list.html#GPLv2
26. Linux kernel source, `include/linux/jiffies.h` (`INITIAL_JIFFIES`): https://raw.githubusercontent.com/torvalds/linux/master/include/linux/jiffies.h
27. Linux kernel source, `net/netfilter/core.c`, `nf_hook_slow()` (cases `NF_ACCEPT`, `NF_DROP`, `NF_QUEUE`, `NF_STOLEN`; `default: WARN_ON_ONCE(1)` for any other verdict, including `NF_REPEAT`), and `include/uapi/linux/netfilter.h` (`NF_REPEAT 4`), read on 2 December 2026: https://raw.githubusercontent.com/torvalds/linux/master/net/netfilter/core.c and https://raw.githubusercontent.com/torvalds/linux/master/include/uapi/linux/netfilter.h
