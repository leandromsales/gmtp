# Linux kernel HAL adapter (`os/linux/kernel/`)

Issue #71: the in-tree `net/gmtp` module consumes the shared portable
`core/` through this adapter, compiled with `-DGMTP_HAL_ENV_LINUX_KERNEL`.

| File | Role |
| --- | --- |
| `gmtp_hal_linux.c` | Clock, timers (`timer_list`), memory (`kmalloc` / `kmem_cache`), locks (`spin_lock_bh`), workqueues, RNG, logging |
| `gmtp_hal_pkt.c` | `sk_buff` packet handles; the core CB is kept off `skb->cb` so a hook does not collide with `IPCB` (H4) |
| `gmtp_nf_hook.c` | Netfilter REPEAT loop (H6), `hook_out` rewrites, IPv4 `linux-ip` transport ops |
| `gmtp_core_compat.c` | `mcc_calc_x()` wrappers over `core/cc/mcc` and `sk_state` ↔ `gmtp_fsm_state` mapping |
| `gmtp_linux.h` | Public helpers for `gmtp/common` (`gmtp_linux_nf_run`, state mapping) |

`gmtp/gmtp.sh --apply` also symlinks `core/`, `hal/include/gmtp_hal.h` and
this directory into `linux/*/.../net/gmtp/` (`core/`, `hal/`, `os-linux/`).
The Makefile compiles them as part of `gmtp.o`, and sets
`GMTP_HAL_LOCK_STORAGE_WORDS=32` so `spinlock_t` still fits on a
PREEMPT_RT + lockdep + `DEBUG_SPINLOCK` build (K1), where the default
128-byte lock storage is too small.

## NF_REPEAT

`nf_hook_slow()` on current mainline has no `NF_REPEAT` case (it hits
`WARN_ON_ONCE` and neither repeats nor frees the packet). The adapter
loops `GMTP_HAL_REPEAT` / `NF_REPEAT` itself, at most `GMTP_HAL_REPEAT_MAX`
(16) times, then continues as `NF_ACCEPT` (H6). The drain of the relay
buffer in `gmtp_inter_close_out()` is an internal loop, so a long queue
cannot exceed that cap. The typo at `output-inter.c:368` (`skb->dev` on
the hooked packet instead of `new_skb->dev` on the copy) is also fixed
here.

## 5.4.21 out-of-tree recipe

The previous loadable-module recipe remains an archive only, in
`linux/host/old/linux-5.4.21`. Do not edit it as the current protocol;
new work goes through `core/` + this adapter + `gmtp/common`.

## NUSE 5.10

The same sources are linked into the NUSE 5.10 tree by `gmtp.sh --apply`.
The adapter uses `timer_delete` on kernels 6.15+ and `del_timer` otherwise,
and compiles the C11 core with `-std=gnu11`.
