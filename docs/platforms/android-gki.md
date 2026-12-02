# GMTP on Android: Generic Kernel Image (GKI) vendor-module feasibility

| Field | Value |
| --- | --- |
| Status | **Study** (support matrix). Recommendation: **OEM-only**; product route is user-space `libgmtp` ([#86](https://github.com/leandromsales/gmtp/issues/86)) |
| Strategy | GMTP kernel module loaded as a vendor module on a GKI kernel, versus user-space GMTP over UDP inside the app |
| Code | `os/android/gki/` (symbol check script and symbol list; no kernel module yet) |
| Branches checked | `android16-6.12` at `ca2bc3667aca`, `android17-6.18` at `091228410b89`, `android18-7.3` at `9034857d7cfb` (heads of the Android Common Kernel on 2026-12-02) |
| GMTP code inspected | `leandromsales/gmtp` `main` at `1b37d38fa` (`gmtp/common`, `gmtp/host`, `linux/patches/host-linux-net-next-latest`) |
| Issues | [#87](https://github.com/leandromsales/gmtp/issues/87) (this study), depends on [#61](https://github.com/leandromsales/gmtp/issues/61) and [#71](https://github.com/leandromsales/gmtp/issues/71); docs [#89](https://github.com/leandromsales/gmtp/issues/89) |
| Last verified | 2026-12-02 (America/Maceio, UTC-3) by GMTP-CRO |

This document follows the platform template from [#69](https://github.com/leandromsales/gmtp/issues/69) where it applies to a feasibility study; sections that only make sense for a shipped port (install, usage, demo, uninstall) say so. All sources were opened on 2026-12-02. Statements marked **[assessment]** are engineering judgement. No device, emulator or build was used for this study and no money was spent.

## 1. Question

The GMTP OS support study (`cro/reports/os-support-study.md` in `leandromsales/bot-gmtp`, commit `a41f7b5`, section 3.2) left one gap: whether the Linux symbols GMTP registers itself with, `inet_add_protocol` and `inet_register_protosw`, are on the GKI Kernel Module Interface (KMI) symbol lists. This study answers that symbol by symbol for the current GKI branches, checks the rest of GMTP's kernel dependencies, and recommends a route.

## 2. How GKI restricts vendor modules (sources)

1. GKI "unif[ies] the core kernel" and moves SoC and board support "into loadable vendor modules" [A1].
2. "Only symbols known to be used by modules as specified in a symbol list are monitored for stability and considered KMI symbols. The corollary is that vendor modules must use only KMI symbols. This constraint is enforced by failing module loads if non-KMI-symbols are required." The KMI "is only stable within the same LTS and Android version of a kernel, such as android14-6.1, android15-6.6 or android16-6.12", and "No KMI stability is maintained for android-mainline" [A2].
3. "The union of all the symbols in all of the symbol list files defines the set of KMI symbols maintained as stable." [A3]
4. Enforcement: GKI kernels use `TRIM_UNUSED_KSYMS=y` with the union of all symbol lists, so "All other symbols are unexported, and loading a module requiring an unexported symbol is denied"; module versioning (`CONFIG_MODVERSIONS`) adds CRC checks at load time [A3].
5. Extension: "vendors are free to add symbols to the KMI at any time"; "you can add new symbols to the KMI for new or existing exported kernel functions, even if the KMI is frozen" [A3]. Each ACK KMI branch goes through development, stabilisation and frozen phases; once frozen, "The KMI can be extended with new exported symbols as long as the interfaces comprising the current KMI aren't affected" [A4].
6. For development, "you can use a GKI kernel build that doesn't include symbol trimming", the `kernel_debug_aarch64` builds on ci.android.com [A3].

## 3. Method

1. **GMTP's dependencies.** All identifiers in `gmtp/common` and `gmtp/host` were intersected with the set of symbols exported (`EXPORT_SYMBOL*`) by the net-next tree that GMTP targets (snapshot `45ad84d2800e`, Linux 7.3.0-rc5), minus functions GMTP defines itself and minus false matches (generic words, compiler-inlined string functions, `div64_u64`, which is inline on 64-bit, and `inet_protos`, which appears only in a comment). Result: **85 exported symbols referenced directly**, listed in `os/android/gki/kmi-required-symbols.txt`. This is a **lower bound**: symbols reached only through static inline helpers or macros (for example the allocator behind `kmalloc` or `alloc_skb`) are not included. The exact list will come from `modpost` once GMTP builds as a module against an ACK tree (#71).
2. **KMI symbol lists.** For each branch, every file under `gki/aarch64/symbols/` was downloaded from the ACK repository at the commit in the header table [A5][A6][A7], and each of the 85 symbols was searched for. The check is reproducible with `os/android/gki/check-kmi-symbols.sh`.
3. **Mainline export check.** `inet_add_protocol` is exported in `net/ipv4/protocol.c` and `inet_register_protosw` in `net/ipv4/af_inet.c` of the net-next snapshot (also visible in mainline [A8][A9]); so they are module-usable on a normal Linux kernel, and their absence from GKI is a KMI-list question, not a missing export.

## 4. Results

### 4.1 The two registration symbols from the study gap

| Symbol | Purpose in GMTP | android16-6.12 | android17-6.18 | android18-7.3 |
| --- | --- | --- | --- | --- |
| `inet_add_protocol` | Receive hook for the GMTP IP protocol number | **not on any list** | **not on any list** | **not on any list** |
| `inet_register_protosw` | Exposes `socket(AF_INET, SOCK_GMTP, IPPROTO_GMTP)` | **not on any list** | on the `xiaomi` list only | **not on any list** |
| `nf_register_net_hook` | Relay hooks (GMTP-Inter) | on the `oplus` list | on the `oplus` list | **not on any list** |

Because the KMI is the union of all lists [A3], a symbol on any partner list (for example `inet_register_protosw` on `android17-6.18`) is exported by every GKI kernel of that branch. `inet_add_protocol` is on no list in any branch, so no GKI kernel of these branches lets a vendor module register a new IPv4 protocol handler.

### 4.2 All 85 direct dependencies

| Branch | Symbol lists | GMTP symbols on the KMI | Missing |
| --- | --- | --- | --- |
| android16-6.12 | 43 | 62 | **23** |
| android17-6.18 | 29 | 73 | **12** |
| android18-7.3 | 5 (`base`, `db845c`, `desktop`, `kunit`, `virtual_device`) | 32 | **53** |

Missing on every branch: `__kfree_skb`, `icmp_err_convert`, `inet_add_protocol`, `inet_ctl_sock_create`, `inet_del_protocol`, `inet_stream_connect`, `inet_twsk_put`, `security_inet_conn_request`, `security_skb_classify_flow`, `sk_stream_wait_connect`, `sk_wait_data`. The full symbol-by-symbol table, with the lists that contain each symbol, is in [Appendix A](#appendix-a-symbol-by-symbol-evidence).

`android18-7.3` has only five symbol lists on 2026-12-02, consistent with an early branch to which partners have not yet added their lists **[assessment]**; its numbers should not be read as a trend.

### 4.3 Blockers that are not symbols

GMTP today is not only a module: it patches core kernel files (`linux/patches/host-linux-net-next-latest/registration.diff`):

1. `include/net/net_namespace.h` adds `struct netns_gmtp gmtp` inside `struct net`. Changing a core structure layout is a KMI break, which a vendor module cannot do and a frozen branch does not accept [A3][A4].
2. `net/core/secure_seq.c` adds and exports `secure_gmtp_sequence_number()`; that code lives in the core kernel, not in a module.
3. `include/uapi/linux/in.h`, `include/linux/net.h` and `include/linux/socket.h` add `IPPROTO_GMTP`, `SOCK_GMTP` (7) and `SOL_GMTP` (300). As plain numbers these can live in a module's own header **[assessment]**, but userspace headers on Android would not carry them.

A GKI vendor module would therefore need GMTP refactored first: per-namespace state through `register_pernet_subsys` with `net_generic` storage instead of a field in `struct net`, and the initial sequence number computed inside the module with its own key **[assessment]**. This is the same separation of OS glue that #61 and #71 already require.

## 5. What a kernel route would require

1. **Symbol-list changes in the ACK.** At least the 11 symbols missing on every branch (12 on `android17-6.18`, 23 on `android16-6.12`) would have to be added to a symbol list of the branch the device uses. AOSP documents that vendors submit and update their own symbol lists, and that symbols can be added even after the KMI freeze if the existing KMI is not affected [A3][A4]. In practice that means an OEM or SoC vendor carrying GMTP in its product kernel and requesting the additions **[assessment]**.
2. **Per-device integration.** The module must be built with the branch's hermetic toolchain [A2] and shipped in the device's dm-verity-protected partitions (for example `/vendor/lib/modules`): "Module-signing is not supported for GKI vendor modules"; instead "Android requires kernel modules to be in the partitions that have dm-verity enabled", and "Unsigned modules are allowed to load as long as they only use symbols appearing on the allowlist" [A10]. An ordinary app therefore cannot install it; only the device maker can **[assessment]**.
3. **Per-branch maintenance.** "No attempt is made to provide ABI stability between different KMI kernel branches" [A3], so every Android release branch needs its own validation.

## 6. Recommendation

1. **Product route: user-space `libgmtp` over UDP in the app (NDK), [#86](https://github.com/leandromsales/gmtp/issues/86).** It needs no kernel change, no OEM, and works on every GKI device **[assessment]**.
2. **Kernel route: OEM-only.** Not pursued by the GMTP program unless an OEM or SoC partner asks for in-kernel GMTP and carries the symbol-list requests. Re-run `check-kmi-symbols.sh` when a new ACK branch is created or when a partner shows interest.
3. **Optional research proof of concept (zero spend, not started).** After #71 makes GMTP a self-contained module without core patches, build it out of tree against `android17-6.18` and load it on Cuttlefish [A11] using a `kernel_debug_aarch64` build without symbol trimming [A3]. That would prove the code builds and runs on an ACK kernel, but **not** that a production GKI device would load it; the loopback acceptance test of #87 applies only to this research build.

## 7. Limits of this study

1. The 85-symbol list is a lower bound (section 3); a `modpost` run against an ACK tree is needed for the exact list.
2. Only `aarch64` symbol lists were read; `x86_64` GKI lists were not checked.
3. Branch heads move; results are tied to the commits in the header table.
4. No module was built and no emulator was run.

## Appendix A: symbol-by-symbol evidence

"yes" means the symbol is on at least one file under `gki/aarch64/symbols/` of that branch at the commit in the header table; the named files are the lists that contain it.

| Symbol | android16-6.12 | android17-6.18 | android18-7.3 |
| --- | --- | --- | --- |
| `__kfree_skb` | **no** | **no** | **no** |
| `__sk_dst_check` | **no** | yes (`xiaomi`) | **no** |
| `__sk_receive_skb` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`) | **no** |
| `consume_skb` | yes (21 lists, e.g. `amlogic`) | yes (16 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `crypto_alloc_shash` | yes (21 lists, e.g. `amlogic`) | yes (14 lists, e.g. `db845c`) | **no** |
| `crypto_shash_init` | **no** | yes (12 lists, e.g. `db845c`) | **no** |
| `crypto_shash_tfm_digest` | yes (5 lists, e.g. `fips140`) | yes (`fips140`, `qcom`) | **no** |
| `current_time` | yes (5 lists, e.g. `amlogic`) | yes (`unisoc`) | **no** |
| `dev_get_by_index_rcu` | yes (4 lists, e.g. `mtk`) | yes (`oplus`, `qcom`, `unisoc`) | **no** |
| `dev_get_by_name` | yes (9 lists, e.g. `amlogic`) | yes (9 lists, e.g. `exynos`) | **no** |
| `dst_release` | yes (8 lists, e.g. `bcmstb`) | yes (5 lists, e.g. `exynos`) | yes (`virtual_device`) |
| `finish_wait` | yes (24 lists, e.g. `amlogic`) | yes (17 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `free_pages` | yes (18 lists, e.g. `amlogic`) | yes (15 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `get_random_bytes` | yes (23 lists, e.g. `amlogic`) | yes (17 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `icmp_err_convert` | **no** | **no** | **no** |
| `inet_accept` | **no** | yes (`xiaomi`) | **no** |
| `inet_add_protocol` | **no** | **no** | **no** |
| `inet_bind` | **no** | yes (`xiaomi`) | **no** |
| `inet_csk_get_port` | yes (19 lists, e.g. `amlogic`) | yes (13 lists, e.g. `db845c`) | **no** |
| `inet_ctl_sock_create` | **no** | **no** | **no** |
| `inet_del_protocol` | **no** | **no** | **no** |
| `inet_getname` | **no** | yes (`xiaomi`) | **no** |
| `inet_ioctl` | yes (`qcom`) | yes (`qcom`) | **no** |
| `inet_register_protosw` | **no** | yes (`xiaomi`) | **no** |
| `inet_release` | **no** | yes (`xiaomi`) | **no** |
| `inet_sendmsg` | **no** | yes (`xiaomi`) | **no** |
| `inet_shutdown` | **no** | yes (`xiaomi`) | **no** |
| `inet_stream_connect` | **no** | **no** | **no** |
| `inet_twsk_put` | **no** | **no** | **no** |
| `inet_unregister_protosw` | **no** | yes (`xiaomi`) | **no** |
| `init_net` | yes (20 lists, e.g. `amlogic`) | yes (15 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `ip_getsockopt` | **no** | yes (`xiaomi`) | **no** |
| `ip_mc_join_group` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`) | **no** |
| `ip_queue_xmit` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`) | **no** |
| `ip_route_output_flow` | yes (6 lists, e.g. `bcmstb`) | yes (4 lists, e.g. `exynos`) | **no** |
| `ip_send_check` | yes (6 lists, e.g. `exynos`) | yes (5 lists, e.g. `exynos`) | **no** |
| `ip_setsockopt` | **no** | yes (`xiaomi`) | **no** |
| `jiffies_to_msecs` | yes (22 lists, e.g. `amlogic`) | yes (16 lists, e.g. `db845c`) | **no** |
| `jiffies_to_timespec64` | yes (`nvidia`) | yes (`nvidia`) | **no** |
| `kfree` | yes (25 lists, e.g. `amlogic`) | yes (18 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `kmem_cache_destroy` | yes (21 lists, e.g. `amlogic`) | yes (15 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `kmem_cache_free` | yes (21 lists, e.g. `amlogic`) | yes (15 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `mod_timer` | yes (22 lists, e.g. `amlogic`) | yes (16 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `nf_register_net_hook` | yes (`oplus`) | yes (`oplus`) | **no** |
| `nf_unregister_net_hook` | yes (`oplus`) | yes (`oplus`) | **no** |
| `prepare_to_wait` | yes (11 lists, e.g. `amlogic`) | yes (5 lists, e.g. `lenovo`) | **no** |
| `proto_register` | yes (9 lists, e.g. `amlogic`) | yes (`db845c`, `pixel_watch`, `qcom`) | yes (`db845c`) |
| `proto_unregister` | yes (9 lists, e.g. `amlogic`) | yes (`db845c`, `pixel_watch`, `qcom`) | yes (`db845c`) |
| `pskb_expand_head` | yes (19 lists, e.g. `amlogic`) | yes (13 lists, e.g. `db845c`) | yes (`db845c`) |
| `register_pernet_subsys` | yes (5 lists, e.g. `bcmstb`) | yes (4 lists, e.g. `mtk`) | **no** |
| `release_sock` | yes (8 lists, e.g. `amlogic`) | yes (5 lists, e.g. `db845c`) | yes (`db845c`) |
| `rtnl_lock` | yes (22 lists, e.g. `amlogic`) | yes (16 lists, e.g. `db845c`) | yes (`virtual_device`) |
| `rtnl_unlock` | yes (22 lists, e.g. `amlogic`) | yes (16 lists, e.g. `db845c`) | yes (`virtual_device`) |
| `schedule_timeout` | yes (22 lists, e.g. `amlogic`) | yes (16 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `security_inet_conn_request` | **no** | **no** | **no** |
| `security_skb_classify_flow` | **no** | **no** | **no** |
| `sg_init_one` | yes (22 lists, e.g. `amlogic`) | yes (17 lists, e.g. `db845c`) | yes (`virtual_device`) |
| `sk_error_report` | yes (7 lists, e.g. `bcmstb`) | yes (4 lists, e.g. `db845c`) | yes (`db845c`) |
| `sk_reset_timer` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`) | **no** |
| `sk_setup_caps` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`) | **no** |
| `sk_stop_timer` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`) | **no** |
| `sk_stream_wait_connect` | **no** | **no** | **no** |
| `sk_wait_data` | **no** | **no** | **no** |
| `skb_checksum` | yes (4 lists, e.g. `nvidia`) | yes (5 lists, e.g. `exynos`) | **no** |
| `skb_clone` | yes (18 lists, e.g. `amlogic`) | yes (14 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `skb_copy` | yes (18 lists, e.g. `amlogic`) | yes (15 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `skb_dequeue` | yes (19 lists, e.g. `amlogic`) | yes (14 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `skb_push` | yes (20 lists, e.g. `amlogic`) | yes (15 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `skb_put` | yes (22 lists, e.g. `amlogic`) | yes (16 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `skb_queue_tail` | yes (19 lists, e.g. `amlogic`) | yes (14 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `skb_set_owner_w` | yes (6 lists, e.g. `db845c`) | yes (4 lists, e.g. `db845c`) | yes (`db845c`) |
| `skb_trim` | yes (19 lists, e.g. `amlogic`) | yes (14 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `skb_unlink` | yes (7 lists, e.g. `amlogic`) | yes (4 lists, e.g. `pixel_watch`) | **no** |
| `sock_common_getsockopt` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`) | **no** |
| `sock_common_recvmsg` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`) | **no** |
| `sock_common_setsockopt` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`) | **no** |
| `sock_create` | yes (`qcom`) | **no** | **no** |
| `sock_no_mmap` | yes (9 lists, e.g. `amlogic`) | yes (`db845c`, `pixel_watch`, `qcom`) | yes (`db845c`) |
| `sock_no_socketpair` | yes (9 lists, e.g. `amlogic`) | yes (`db845c`, `pixel_watch`, `qcom`) | yes (`db845c`) |
| `sock_release` | yes (20 lists, e.g. `amlogic`) | yes (13 lists, e.g. `db845c`) | yes (`db845c`) |
| `sock_wmalloc` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`) | **no** |
| `timer_delete` | yes (21 lists, e.g. `amlogic`) | yes (16 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `timer_delete_sync` | yes (22 lists, e.g. `amlogic`) | yes (16 lists, e.g. `db845c`) | yes (`db845c`, `virtual_device`) |
| `timespec64_to_jiffies` | yes (`amlogic`, `qcom`) | yes (`qcom`) | **no** |
| `unregister_pernet_subsys` | yes (5 lists, e.g. `bcmstb`) | yes (4 lists, e.g. `mtk`) | **no** |

## References

1. [A1] Android Open Source Project, Generic Kernel Image (GKI) project: <https://source.android.com/docs/core/architecture/kernel/generic-kernel-image>
2. [A2] Android Open Source Project, Maintain a stable kernel module interface: <https://source.android.com/docs/core/architecture/kernel/stable-kmi>
3. [A3] Android Open Source Project, Android kernel ABI monitoring (symbol lists, extending the KMI, runtime enforcement): <https://source.android.com/docs/core/architecture/kernel/abi-monitor>
4. [A4] Android Open Source Project, Android common kernels (ACK KMI branch lifecycle): <https://source.android.com/docs/core/architecture/kernel/android-common>
5. [A5] ACK `android16-6.12` symbol lists at `ca2bc3667aca`: <https://android.googlesource.com/kernel/common/+/ca2bc3667acad24af92551dd9498972ae8085d7a/gki/aarch64/symbols/>
6. [A6] ACK `android17-6.18` symbol lists at `091228410b89`: <https://android.googlesource.com/kernel/common/+/091228410b89fcdba93e3dad33917ca0987e1e12/gki/aarch64/symbols/>
7. [A7] ACK `android18-7.3` symbol lists at `9034857d7cfb`: <https://android.googlesource.com/kernel/common/+/9034857d7cfb990421fcdadab3c5523938f2a0f4/gki/aarch64/symbols/>
8. [A8] Linux, `net/ipv4/protocol.c` (`EXPORT_SYMBOL(inet_add_protocol)`): <https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/net/ipv4/protocol.c>
9. [A9] Linux, `net/ipv4/af_inet.c` (`EXPORT_SYMBOL(inet_register_protosw)`): <https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/net/ipv4/af_inet.c>
10. [A10] Android Open Source Project, Loadable kernel modules: <https://source.android.com/docs/core/architecture/kernel/loadable-kernel-modules>
11. [A11] Android Open Source Project, Cuttlefish virtual Android devices: <https://source.android.com/docs/devices/cuttlefish>
