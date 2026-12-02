# GMTP on Android: Generic Kernel Image (GKI) vendor-module feasibility

| Field | Value |
| --- | --- |
| Status | **Study** (support matrix). Recommendation: **OEM-only**; product route is user-space `libgmtp` ([#86](https://github.com/leandromsales/gmtp/issues/86)) |
| Strategy | GMTP kernel module loaded as a vendor module on a GKI kernel, versus user-space GMTP over UDP inside the app |
| Code | `os/android/gki/` (`check_kmi_symbols.py`, its wrapper `check-kmi-symbols.sh`, regression test, and the symbol list; no kernel module yet) |
| Branches checked | `android16-6.12` at `ca2bc3667aca`, `android17-6.18` at `091228410b89`, `android18-7.3` at `9034857d7cfb`, and the shipping branches `android15-6.6` at `ae01bac6d1d4` and `android14-6.1` at `fc6cc9bb3255` (heads of the Android Common Kernel on 2026-12-02; full SHAs in section 3). `android13-5.15` and `android12-5.10` were not checked (section 7) |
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

1. **GMTP's dependencies.** Identifiers in live code (comments stripped) of `gmtp/common` and `gmtp/host` (most files under `gmtp/host/net/gmtp` are symlinks into `gmtp/common`; each real file is counted once) were taken from two sources: (a) the symbols exported (`EXPORT_SYMBOL*`) by the net-next tree that GMTP targets (snapshot `45ad84d2800e`, Linux 7.3.0-rc5), minus functions GMTP defines itself and minus false matches; (b) 21 functions that GMTP calls but that net-next does **not** export, because GMTP is always built in today (`scripts/config --enable GMTP`), so these calls were never tested as module imports. Result: **109 symbols**, listed in `os/android/gki/kmi-required-symbols.txt`; every entry was verified to have a live (non-comment) use. Compared with the first version of this study, two symbols that appeared only inside a commented-out block (`crypto_shash_init`, `sg_init_one` in the old `gmtp_build_md5`) were removed, and `jiffies`, `memcpy`, `memset`, `memcmp` and `sprintf` were kept because they are real module imports (an exported data symbol and out-of-line string functions). Still a **lower bound**: symbols reached only through static inline helpers or macros (for example the allocator behind `kmalloc` or `alloc_skb`) are not listed. The exact list will come from `modpost` once GMTP builds as a module against an ACK tree (#71).
2. **KMI symbol lists.** For each branch, every symbol list file at the commit in the table below was downloaded [A5][A6][A7] and parsed the way AOSP Kleaf does it: `abi/flatten_symbol_list.py` reads the file with Python `configparser` and takes the entries of sections whose name ends in `symbol_list` or `whitelist` [A12]; indentation does not matter. Partner lists mix indented and unindented entries (for example `xiaomi` in `android16-6.12` has 195 unindented lines). An earlier version of the checker matched only entries indented by exactly two spaces and so reported false "missing" results; it is fixed and covered by a regression test. As a second, independent check the script can also parse with a whitespace-stripping parser (`--simple-parser`); both parsers returned identical sets for every list on every branch. On `android14-6.1` and `android15-6.6` the lists are the `android/abi_gki_aarch64*` files, which match the lists wired into `BUILD.bazel` of those commits (all except `abi_gki_aarch64_type_visibility`, which is not a symbol list) [A13].
3. **Export check in the target kernel.** A symbol that is on no list may still be exported by the kernel source, in which case a symbol-list addition is enough; or not exported at all, in which case an ACK patch is needed first. For every symbol missing from the KMI the script downloads the source of `net`, `lib`, `kernel`, `mm`, `crypto`, `security`, `fs` and `arch/arm64` at the same commit and looks for `EXPORT_SYMBOL`, `EXPORT_SYMBOL_GPL` (and the `_NS` variants) and `EXPORT_IPV6_MOD`. `EXPORT_IPV6_MOD(x)` expands to nothing unless `CONFIG_IPV6` is a module (`include/net/ip.h` at `android17-6.18` [A18]), and `net/ipv6/Kconfig` defaults `IPV6` to `y` and `gki_defconfig` does not set `CONFIG_IPV6` itself, so such a symbol is not exported on GKI **[assessment]**; the script reports it as a separate class. A symbol defined outside the searched directories would be reported "not exported"; no such case was found (all "not exported" results are `net/ipv4` functions, `sk_stream_wait_close` (`net/core/stream.c`) on `android18-7.3`, plus `timer_delete*` on `android14-6.1`; see section 4.2).
4. **Mainline export check.** `inet_add_protocol` is exported in `net/ipv4/protocol.c` and `inet_register_protosw` in `net/ipv4/af_inet.c` of the net-next snapshot (also visible in mainline [A8][A9]), so they are module-usable on a normal Linux kernel and their absence from a GKI list is a KMI-list question, not a missing export.
5. **Reproduction.** Run from `os/android/gki/`; the commits are pinned with `BRANCH@COMMIT`, so the numbers do not change when branch heads move. The tool needs Python 3.8+ and network access only; it retries HTTP 5xx and 429 three times, uses no GNU-specific `base64` or `grep`, and exits 0 (ok), 1 (`--fail-on-missing` and a symbol is missing) or 2 (usage or network error).

   ```sh
   cd os/android/gki
   python3 test_check_kmi_symbols.py       # offline regression test
   python3 check_kmi_symbols.py --exports --simple-parser \
     android16-6.12@ca2bc3667acad24af92551dd9498972ae8085d7a \
     android17-6.18@091228410b89fcdba93e3dad33917ca0987e1e12 \
     android18-7.3@9034857d7cfb990421fcdadab3c5523938f2a0f4 \
     android15-6.6@ae01bac6d1d443381b039cd00c15a94501dd6c94 \
     android14-6.1@fc6cc9bb3255e34c5d0fc8a0da0f010f85be2ba6
   # Appendix A: same command for the first three branches with --markdown (drop --simple-parser)
   # Appendix B: same for the last two branches with --markdown
   ```

## 4. Results

### 4.1 The registration symbols from the study gap

| Symbol | Purpose in GMTP | android14-6.1 | android15-6.6 | android16-6.12 | android17-6.18 | android18-7.3 |
| --- | --- | --- | --- | --- | --- | --- |
| `inet_add_protocol` | Receive hook for the GMTP IP protocol number | **not on any list** | on the `siengine` list only | **not on any list** | **not on any list** | **not on any list** |
| `inet_register_protosw` | Exposes `socket(AF_INET, SOCK_GMTP, IPPROTO_GMTP)` | **not on any list** | on the `siengine` list only | on the `xiaomi` list only | on the `xiaomi` list only | **not on any list** |
| `nf_register_net_hook` | Relay hooks (GMTP-Inter) | on the `oplus` list | on the `oplus` list | on the `oplus` list | on the `oplus` list | **not on any list** |

Because the KMI is the union of all lists [A3], a symbol on any partner list is exported by every GKI kernel of that branch. `inet_add_protocol` is on no list of the three newest branches (`android16-6.12` and later) and on no list of `android14-6.1`; on `android15-6.6` it (and `inet_del_protocol`) is on the `siengine` list, so on that branch the two registration calls exist. On the three newest branches no GKI kernel lets a vendor module register a new IPv4 protocol handler without a symbol-list addition. An earlier version of this table said `inet_register_protosw` was on no list of `android16-6.12`; that came from the checker bug described in section 3 and is corrected here.

### 4.2 All 109 direct dependencies

| Branch | Commit | Symbol lists | GMTP symbols on the KMI | Missing | Missing, but exported (list addition is enough) | Missing and not usable (needs an ACK export patch) |
| --- | --- | --- | --- | --- | --- | --- |
| android14-6.1 | `fc6cc9bb3255` | 34 | 64 | **45**[^timer-rename] | 43 | 2 |
| android15-6.6 | `ae01bac6d1d4` | 36 | 77 | **32** | 32 | 0 |
| android16-6.12 | `ca2bc3667aca` | 43 | 77 | **32** | 32 | 0 |
| android17-6.18 | `091228410b89` | 29 | 76 | **33** | 21 | 12 |
| android18-7.3 | `9034857d7cfb` | 5 | 35 | **74** | 53 | 21 |

[^timer-rename]: Two of the 45 are the Linux 6.2 names `timer_delete` and `timer_delete_sync`. GMTP's compat header (`gmtp_compat.h`, `#if LINUX_VERSION_CODE < KERNEL_VERSION(6, 2, 0)`) maps them to `del_timer` and `del_timer_sync`, which are present on 16 `android14-6.1` lists each. For a module built for 6.1 the effective counts are therefore 43 missing and 0 not usable (item 5).

Each missing symbol is classified by the source of the same ACK commit (section 3): "exported" means a symbol-list addition would be enough; "not usable" means the symbol is not exported at all, or only through `EXPORT_IPV6_MOD`, so an ACK source patch must export it before any list can carry it, and AOSP allows extending the KMI only "for new or existing exported kernel functions" [A3].

1. **Missing on every one of the three newest branches: 32 symbols.** These are 11 symbols from the first version of this study (`__kfree_skb`, `icmp_err_convert`, `inet_add_protocol`, `inet_ctl_sock_create`, `inet_del_protocol`, `inet_stream_connect`, `inet_twsk_put`, `security_inet_conn_request`, `security_skb_classify_flow`, `sk_stream_wait_connect`, `sk_wait_data`) plus 21 functions that GMTP calls but that net-next does not export (`__inet_inherit_port`, `inet_csk_clear_xmit_timers`, `inet_csk_clone_lock`, `inet_csk_complete_hashdance`, `inet_csk_destroy_sock`, `inet_csk_init_xmit_timers`, `inet_csk_listen_start`, `inet_csk_listen_stop`, `inet_csk_prepare_forced_close`, `inet_csk_reqsk_queue_drop`, `inet_csk_reqsk_queue_drop_and_put`, `inet_csk_reqsk_queue_hash_add`, `inet_csk_route_child_sock`, `inet_csk_route_req`, `inet_ehash_locks_alloc`, `inet_ehash_nolisten`, `inet_hash_connect`, `inet_put_port`, `inet_reqsk_alloc`, `ip_build_and_send_pkt`, `sk_stream_wait_close`). None of the 21 is on any list of any branch checked.
2. **`android16-6.12`:** all 32 missing symbols are exported in source (13 of them as `EXPORT_SYMBOL_GPL`), so the kernel route needs 32 list additions and no kernel patch. **`android15-6.6`:** its own 32 missing symbols are all exported too, but the set is slightly different (see Appendix B): compared with the 32 that are missing on every one of the three newest branches, `android15-6.6` has `__kfree_skb`, `inet_add_protocol` and `inet_del_protocol` on the `siengine` list, and additionally misses `inet_accept`, `inet_getname` and `sock_create`. `android16-6.12` and `android17-6.18` have 43 and 29 lists; the difference in the number of missing symbols (32 against 33) is not a trend.
3. **`android17-6.18`: 12 of the 21 are not usable.** Ten are not exported at all (`inet_csk_clear_xmit_timers`, `inet_csk_clone_lock`, `inet_csk_complete_hashdance`, `inet_csk_init_xmit_timers`, `inet_csk_listen_start`, `inet_csk_reqsk_queue_drop`, `inet_csk_reqsk_queue_hash_add`, `inet_csk_route_req`, `inet_ehash_locks_alloc`, `inet_hash_connect`) and two use `EXPORT_IPV6_MOD` (`inet_csk_reqsk_queue_drop_and_put`, `inet_ehash_nolisten`). The ACK would need an export patch for each before a vendor could request list additions.
4. **`android18-7.3`: 21 not usable**, which are the 21 functions above, consistent with net-next 7.3.0-rc5. This branch has only five symbol lists on 2026-12-02, consistent with an early branch to which partners have not yet added their lists **[assessment]**; its numbers should not be read as a trend.
5. **`android14-6.1`: 45 missing, 2 not usable in the raw checker output**, both of them the naming difference above (`timer_delete` / `timer_delete_sync` on a 6.1 kernel that still exports `del_timer` / `del_timer_sync`; `kernel/time/timer.c` at `fc6cc9bb3255`). GMTP already maps the new names to the old ones in `gmtp_compat.h` for `LINUX_VERSION_CODE < KERNEL_VERSION(6, 2, 0)`, and both old names are on 16 `android14-6.1` lists, so for a module built for 6.1 the **effective counts are 43 missing and 0 not usable**. This is not a blocker **[assessment]**. 31 of the 45 raw missing symbols are in the set of 32 above; the other 14 are on the lists of the newer branches but not on those of `android14-6.1` (for example `inet_register_protosw`, `inet_accept`, `inet_bind`, `inet_release`, `inet_sendmsg`, `ip_setsockopt`).

The full symbol-by-symbol tables, with the lists that contain each symbol, are in [Appendix A](#appendix-a-symbol-by-symbol-evidence-newest-branches) and [Appendix B](#appendix-b-symbol-by-symbol-evidence-shipping-branches); both are the output of `check_kmi_symbols.py --markdown` and are not edited by hand.

### 4.3 Blockers that are not symbols

GMTP today is not only a module: it patches core kernel files (`linux/patches/host-linux-net-next-latest/registration.diff`):

1. `include/net/net_namespace.h` adds `struct netns_gmtp gmtp` inside `struct net`. Changing a core structure layout is a KMI break, which a vendor module cannot do and a frozen branch does not accept [A3][A4].
2. `net/core/secure_seq.c` adds and exports `secure_gmtp_sequence_number()`; that code lives in the core kernel, not in a module.
3. `include/uapi/linux/in.h`, `include/linux/net.h` and `include/linux/socket.h` add `IPPROTO_GMTP`, `SOCK_GMTP` (7) and `SOL_GMTP` (300). As plain numbers these can live in a module's own header **[assessment]**, but userspace headers on Android would not carry them.

A GKI vendor module would therefore need GMTP refactored first: per-namespace state through `register_pernet_subsys` with `net_generic` storage instead of a field in `struct net`, and the initial sequence number computed inside the module with its own key **[assessment]**. This is the same separation of OS glue that #61 and #71 already require.

### 4.4 Other feasibility dimensions

1. **SELinux.** In the net-next snapshot, `socket_type_to_security_class()` maps an `AF_INET` socket whose type is not `SOCK_STREAM`, `SOCK_SEQPACKET` or `SOCK_DGRAM` (`SOCK_GMTP` is 7) to `SECCLASS_RAWIP_SOCKET` (`security/selinux/hooks.c`, `PF_INET` case) [A14]. In the AOSP platform policy, apps get only unprivileged ioctls on `rawip_socket` (`private/app.te`) and `neverallowxperm` rules cover privileged ioctls on it for untrusted apps (`private/app_neverallows.te`) [A15]. I found no rule in the files inspected that lets an `untrusted_app` create a `rawip_socket`; whether the platform policy already allows it needs a policy test on a device **[assessment]**. Either way a GMTP socket would be a raw-IP-class socket for SELinux, and a change of the app policy would be an OEM or platform decision, not an app decision.
2. **Rooted or unlocked-bootloader devices.** A user who controls the device could `insmod` a module built for a trimmed GKI only if all its symbols are on the device's list; with an untrimmed (debug) kernel any exported symbol works. That is a developer and research setting, not a product route, and it is out of scope for support **[assessment]**.
3. **In-kernel GMTP over UDP ([PR #125](https://github.com/leandromsales/gmtp/pull/125), spec under review).** Its UDP-tunnel symbols `udp_sock_create4`, `setup_udp_tunnel_sock` and `udp_tunnel_sock_release` are on the KMI of `android16-6.12` (`bcmstb`, `mtk`, `nvidia`, `qcom`) and `android17-6.18` (`qcom`, `xiaomi`), as is `inet_csk_get_port` (checker run on 2026-12-02). That design would remove the need for `inet_add_protocol` and the IP-protocol registration, but a connection-oriented GMTP socket would still call the `inet_csk_*` and `inet_hash_*`/`inet_*` functions of the 32-symbol set, or reimplement them, so the blocker list shrinks only if GMTP stops using the `inet_connection_sock` machinery **[assessment]**.
4. **`VpnService` (no root).** An app can build its own user-space tunnel with `VpnService`, which "creates a virtual network interface, configures addresses and routing rules, and returns a file descriptor to the application" [A16]. Packets read from it are IP packets, so an app could carry or terminate GMTP-over-UDP without a kernel module. It shows a system VPN indication and takes over the user's routing, so it suits specific products rather than a general GMTP transport **[assessment]**; it is an alternative to the NDK route of section 6, not a kernel route.
5. **Licensing.** 13 of the 32 missing symbols on `android16-6.12` are `EXPORT_SYMBOL_GPL` (for example `ip_build_and_send_pkt`, `inet_csk_listen_start`, `inet_hash_connect`). The kernel refuses to link modules that are not GPL-compatible against such symbols [A17], so a GMTP vendor module must declare a GPL-compatible `MODULE_LICENSE`. That fits the GPL-2.0-only kernel part of GMTP; the licence analysis for the multi-OS program is in [PR #124](https://github.com/leandromsales/gmtp/pull/124) (#92) and the user-space part (AGPL-3.0-only today) is a separate question there.

## 5. What a kernel route would require

1. **Symbol-list changes in the ACK.** At least 32 symbols would have to be added to a symbol list of the branch the device uses (`android16-6.12`, `android15-6.6`: all 32 are exported in source, so list additions are enough; 13 are GPL-only). On `android17-6.18` and `android18-7.3`, 12 and 21 of them are not exported in the ACK source, so an ACK kernel patch exporting them has to come first, because the KMI can be extended only "for new or existing exported kernel functions" [A3]. AOSP documents that vendors submit and update their own symbol lists, and that symbols can be added even after the KMI freeze if the existing KMI is not affected [A3][A4]. In practice that means an OEM or SoC vendor carrying GMTP in its product kernel, requesting the additions and, on newer branches, upstreaming or carrying the export patches **[assessment]**. The count of 32 is a lower bound (section 3).
2. **Per-device integration.** The module must be built with the branch's hermetic toolchain [A2] and shipped in the device's dm-verity-protected partitions (for example `/vendor/lib/modules`): "Module-signing is not supported for GKI vendor modules"; instead "Android requires kernel modules to be in the partitions that have dm-verity enabled", and "Unsigned modules are allowed to load as long as they only use symbols appearing on the allowlist" [A10]. An ordinary app therefore cannot install it; only the device maker can **[assessment]**.
3. **Per-branch maintenance.** "No attempt is made to provide ABI stability between different KMI kernel branches" [A3], so every Android release branch needs its own validation.

## 6. Recommendation

1. **Product route: user-space `libgmtp` over UDP in the app (NDK), [#86](https://github.com/leandromsales/gmtp/issues/86).** It needs no kernel change, no OEM, and works on every GKI device **[assessment]**.
2. **Kernel route: OEM-only.** Not pursued by the GMTP program unless an OEM or SoC partner asks for in-kernel GMTP and carries the symbol-list requests. Re-run `check_kmi_symbols.py` (or `check-kmi-symbols.sh`) when a new ACK branch is created or when a partner shows interest.
3. **Optional research proof of concept (zero spend, not started).** After #71 makes GMTP a self-contained module without core patches, build it out of tree against `android16-6.12` and load it on Cuttlefish [A11] using a `kernel_debug_aarch64` build without symbol trimming [A3]. `android16-6.12` is the target because all 32 symbols GMTP needs beyond the KMI are exported in its source; on `android17-6.18` twelve of them are not exported at all and the module would fail at modpost or load even on an untrimmed build unless the ACK is patched to export them. That would prove the code builds and runs on an ACK kernel, but **not** that a production GKI device would load it; the loopback acceptance test of #87 applies only to this research build.

## 7. Limits of this study

1. The 109-symbol list is a lower bound (section 3); a `modpost` run against an ACK tree is needed for the exact list. The "not exported" results were computed from ACK source, not from a build.
2. Only `aarch64` symbol lists were read; `x86_64` GKI lists were not checked.
3. Branch heads move; results are tied to the commits in section 3 and can be reproduced with `BRANCH@COMMIT`.
4. Shipping branches: `android14-6.1` and `android15-6.6` are checked (Appendix B). `android13-5.15` and `android12-5.10`, which older devices still run, were **not** checked; the recommendation (OEM-only kernel route) applies per device kernel, and the script can be pointed at them (the lists are in `android/abi_gki_aarch64*` as on `android14-6.1`), but I did not run it **[assessment]**.
5. No module was built, no emulator was run, and no SELinux policy was tested on a device.
6. The source search covers `net`, `lib`, `kernel`, `mm`, `crypto`, `security`, `fs` and `arch/arm64` (section 3); a symbol defined elsewhere would be misreported as not exported.

## Appendix A: symbol-by-symbol evidence (newest branches)

Generated by `check_kmi_symbols.py --exports --markdown` for the three commits in section 3; do not edit by hand. "yes" means the symbol is on at least one symbol list of that branch (the lists that contain it are named, or counted); "**no**" is followed by the export class from the source of the same commit: "exported" (a list addition is enough), "exported (GPL only)", "exported only by EXPORT_IPV6_MOD" or "not exported" (an ACK patch is needed).

| Symbol | android16-6.12 | android17-6.18 | android18-7.3 |
| --- | --- | --- | --- |
| `__inet_inherit_port` | **no** (exported (GPL only)) | **no** (exported (GPL only)) | **no** (not exported) |
| `__kfree_skb` | **no** (exported) | **no** (exported) | **no** (exported) |
| `__sk_dst_check` | yes (`xiaomi`) | yes (`xiaomi`) | **no** (exported) |
| `__sk_receive_skb` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`) | **no** (exported) |
| `consume_skb` | yes (21 lists, e.g. `amlogic`, `bcmstb`) | yes (16 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `crypto_alloc_shash` | yes (21 lists, e.g. `amlogic`, `bcmstb`) | yes (14 lists, e.g. `db845c`, `desktop`) | **no** (exported (GPL only)) |
| `crypto_shash_tfm_digest` | yes (5 lists, e.g. `fips140`, `mtk`) | yes (`fips140`, `qcom`) | **no** (exported (GPL only)) |
| `current_time` | yes (5 lists, e.g. `amlogic`, `honor`) | yes (`unisoc`) | **no** (exported) |
| `dev_get_by_index_rcu` | yes (4 lists, e.g. `mtk`, `nvidia`) | yes (4 lists, e.g. `oplus`, `qcom`) | **no** (exported) |
| `dev_get_by_name` | yes (9 lists, e.g. `amlogic`, `bcmstb`) | yes (9 lists, e.g. `exynos`, `mtk`) | **no** (exported) |
| `dst_release` | yes (8 lists, e.g. `bcmstb`, `desktop`) | yes (6 lists, e.g. `exynos`, `pixel_watch`) | yes (`virtual_device`) |
| `finish_wait` | yes (24 lists, e.g. `amlogic`, `bcmstb`) | yes (17 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `free_pages` | yes (18 lists, e.g. `amlogic`, `bcmstb`) | yes (15 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `get_random_bytes` | yes (23 lists, e.g. `amlogic`, `bcmstb`) | yes (17 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `icmp_err_convert` | **no** (exported) | **no** (exported) | **no** (exported) |
| `inet_accept` | yes (`xiaomi`) | yes (`xiaomi`) | **no** (exported) |
| `inet_add_protocol` | **no** (exported) | **no** (exported) | **no** (exported) |
| `inet_bind` | yes (`xiaomi`) | yes (`xiaomi`) | **no** (exported) |
| `inet_csk_clear_xmit_timers` | **no** (exported) | **no** (not exported) | **no** (not exported) |
| `inet_csk_clone_lock` | **no** (exported (GPL only)) | **no** (not exported) | **no** (not exported) |
| `inet_csk_complete_hashdance` | **no** (exported) | **no** (not exported) | **no** (not exported) |
| `inet_csk_destroy_sock` | **no** (exported) | **no** (exported) | **no** (not exported) |
| `inet_csk_get_port` | yes (19 lists, e.g. `amlogic`, `bcmstb`) | yes (13 lists, e.g. `db845c`, `desktop`) | **no** (exported (GPL only)) |
| `inet_csk_init_xmit_timers` | **no** (exported) | **no** (not exported) | **no** (not exported) |
| `inet_csk_listen_start` | **no** (exported (GPL only)) | **no** (not exported) | **no** (not exported) |
| `inet_csk_listen_stop` | **no** (exported (GPL only)) | **no** (exported (GPL only)) | **no** (not exported) |
| `inet_csk_prepare_forced_close` | **no** (exported) | **no** (exported) | **no** (not exported) |
| `inet_csk_reqsk_queue_drop` | **no** (exported) | **no** (not exported) | **no** (not exported) |
| `inet_csk_reqsk_queue_drop_and_put` | **no** (exported) | **no** (exported only by EXPORT_IPV6_MOD) | **no** (not exported) |
| `inet_csk_reqsk_queue_hash_add` | **no** (exported (GPL only)) | **no** (not exported) | **no** (not exported) |
| `inet_csk_route_child_sock` | **no** (exported (GPL only)) | **no** (exported (GPL only)) | **no** (not exported) |
| `inet_csk_route_req` | **no** (exported (GPL only)) | **no** (not exported) | **no** (not exported) |
| `inet_ctl_sock_create` | **no** (exported (GPL only)) | **no** (exported (GPL only)) | **no** (exported (GPL only)) |
| `inet_del_protocol` | **no** (exported) | **no** (exported) | **no** (exported) |
| `inet_ehash_locks_alloc` | **no** (exported (GPL only)) | **no** (not exported) | **no** (not exported) |
| `inet_ehash_nolisten` | **no** (exported (GPL only)) | **no** (exported only by EXPORT_IPV6_MOD) | **no** (not exported) |
| `inet_getname` | yes (`xiaomi`) | yes (`xiaomi`) | **no** (exported) |
| `inet_hash_connect` | **no** (exported (GPL only)) | **no** (not exported) | **no** (not exported) |
| `inet_ioctl` | yes (`qcom`) | yes (`qcom`) | **no** (exported) |
| `inet_put_port` | **no** (exported) | **no** (exported) | **no** (not exported) |
| `inet_register_protosw` | yes (`xiaomi`) | yes (`xiaomi`) | **no** (exported) |
| `inet_release` | yes (`xiaomi`) | yes (`xiaomi`) | **no** (exported) |
| `inet_reqsk_alloc` | **no** (exported) | **no** (exported) | **no** (not exported) |
| `inet_sendmsg` | yes (`xiaomi`) | yes (`xiaomi`) | **no** (exported) |
| `inet_shutdown` | yes (`xiaomi`) | yes (`xiaomi`) | **no** (exported) |
| `inet_stream_connect` | **no** (exported) | **no** (exported) | **no** (exported) |
| `inet_twsk_put` | **no** (exported (GPL only)) | **no** (exported (GPL only)) | **no** (exported (GPL only)) |
| `inet_unregister_protosw` | yes (`xiaomi`) | yes (`xiaomi`) | **no** (exported) |
| `init_net` | yes (20 lists, e.g. `amlogic`, `bcmstb`) | yes (15 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `ip_build_and_send_pkt` | **no** (exported (GPL only)) | **no** (exported (GPL only)) | **no** (not exported) |
| `ip_getsockopt` | yes (`xiaomi`) | yes (`xiaomi`) | **no** (exported) |
| `ip_mc_join_group` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`) | **no** (exported) |
| `ip_queue_xmit` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`) | **no** (exported) |
| `ip_route_output_flow` | yes (6 lists, e.g. `bcmstb`, `exynos`) | yes (5 lists, e.g. `exynos`, `pixel_watch`) | **no** (exported (GPL only)) |
| `ip_send_check` | yes (6 lists, e.g. `exynos`, `mtk`) | yes (6 lists, e.g. `exynos`, `nvidia`) | **no** (exported) |
| `ip_setsockopt` | yes (`xiaomi`) | yes (`xiaomi`) | **no** (exported) |
| `jiffies` | yes (23 lists, e.g. `amlogic`, `bcmstb`) | yes (17 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `jiffies_to_msecs` | yes (22 lists, e.g. `amlogic`, `bcmstb`) | yes (16 lists, e.g. `db845c`, `desktop`) | **no** (exported) |
| `jiffies_to_timespec64` | yes (`nvidia`) | yes (`nvidia`) | **no** (exported) |
| `kfree` | yes (25 lists, e.g. `amlogic`, `bcmstb`) | yes (18 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `kmem_cache_destroy` | yes (21 lists, e.g. `amlogic`, `bcmstb`) | yes (15 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `kmem_cache_free` | yes (21 lists, e.g. `amlogic`, `bcmstb`) | yes (15 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `memcmp` | yes (20 lists, e.g. `amlogic`, `bcmstb`) | yes (15 lists, e.g. `db845c`, `desktop`) | **no** (exported) |
| `memcpy` | yes (25 lists, e.g. `amlogic`, `bcmstb`) | yes (18 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `memset` | yes (25 lists, e.g. `amlogic`, `bcmstb`) | yes (18 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `mod_timer` | yes (22 lists, e.g. `amlogic`, `bcmstb`) | yes (16 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `nf_register_net_hook` | yes (`oplus`) | yes (`oplus`) | **no** (exported) |
| `nf_unregister_net_hook` | yes (`oplus`) | yes (`oplus`) | **no** (exported) |
| `prepare_to_wait` | yes (11 lists, e.g. `amlogic`, `bcmstb`) | yes (5 lists, e.g. `lenovo`, `mtk`) | **no** (exported) |
| `proto_register` | yes (9 lists, e.g. `amlogic`, `bcmstb`) | yes (4 lists, e.g. `db845c`, `pixel_watch`) | yes (`db845c`) |
| `proto_unregister` | yes (9 lists, e.g. `amlogic`, `bcmstb`) | yes (4 lists, e.g. `db845c`, `pixel_watch`) | yes (`db845c`) |
| `pskb_expand_head` | yes (19 lists, e.g. `amlogic`, `bcmstb`) | yes (13 lists, e.g. `db845c`, `desktop`) | yes (`db845c`) |
| `register_pernet_subsys` | yes (5 lists, e.g. `bcmstb`, `mtk`) | yes (5 lists, e.g. `mtk`, `pixel`) | **no** (exported (GPL only)) |
| `release_sock` | yes (8 lists, e.g. `amlogic`, `bcmstb`) | yes (5 lists, e.g. `db845c`, `nvidia`) | yes (`db845c`) |
| `rtnl_lock` | yes (22 lists, e.g. `amlogic`, `bcmstb`) | yes (16 lists, e.g. `db845c`, `desktop`) | yes (`virtual_device`) |
| `rtnl_unlock` | yes (22 lists, e.g. `amlogic`, `bcmstb`) | yes (16 lists, e.g. `db845c`, `desktop`) | yes (`virtual_device`) |
| `schedule_timeout` | yes (22 lists, e.g. `amlogic`, `bcmstb`) | yes (16 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `security_inet_conn_request` | **no** (exported) | **no** (exported) | **no** (exported) |
| `security_skb_classify_flow` | **no** (exported) | **no** (exported) | **no** (exported) |
| `sk_error_report` | yes (7 lists, e.g. `bcmstb`, `db845c`) | yes (5 lists, e.g. `db845c`, `nvidia`) | yes (`db845c`) |
| `sk_reset_timer` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`) | **no** (exported) |
| `sk_setup_caps` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`, `xiaomi`) | **no** (exported (GPL only)) |
| `sk_stop_timer` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`, `xiaomi`) | **no** (exported) |
| `sk_stream_wait_close` | **no** (exported) | **no** (exported) | **no** (not exported) |
| `sk_stream_wait_connect` | **no** (exported) | **no** (exported) | **no** (exported) |
| `sk_wait_data` | **no** (exported) | **no** (exported) | **no** (exported) |
| `skb_checksum` | yes (4 lists, e.g. `nvidia`, `pixel`) | yes (5 lists, e.g. `exynos`, `pixel`) | **no** (exported) |
| `skb_clone` | yes (18 lists, e.g. `amlogic`, `bcmstb`) | yes (15 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `skb_copy` | yes (18 lists, e.g. `amlogic`, `bcmstb`) | yes (15 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `skb_dequeue` | yes (19 lists, e.g. `amlogic`, `bcmstb`) | yes (14 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `skb_push` | yes (20 lists, e.g. `amlogic`, `bcmstb`) | yes (15 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `skb_put` | yes (22 lists, e.g. `amlogic`, `bcmstb`) | yes (16 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `skb_queue_tail` | yes (19 lists, e.g. `amlogic`, `bcmstb`) | yes (14 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `skb_set_owner_w` | yes (6 lists, e.g. `db845c`, `mtk`) | yes (4 lists, e.g. `db845c`, `pixel_watch`) | yes (`db845c`) |
| `skb_trim` | yes (19 lists, e.g. `amlogic`, `bcmstb`) | yes (14 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `skb_unlink` | yes (7 lists, e.g. `amlogic`, `bcmstb`) | yes (4 lists, e.g. `pixel_watch`, `qcom`) | **no** (exported) |
| `sock_common_getsockopt` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`, `xiaomi`) | **no** (exported) |
| `sock_common_recvmsg` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`) | **no** (exported) |
| `sock_common_setsockopt` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`, `xiaomi`) | **no** (exported) |
| `sock_create` | yes (`qcom`) | **no** (exported) | **no** (exported) |
| `sock_no_mmap` | yes (9 lists, e.g. `amlogic`, `bcmstb`) | yes (4 lists, e.g. `db845c`, `pixel_watch`) | yes (`db845c`) |
| `sock_no_socketpair` | yes (9 lists, e.g. `amlogic`, `bcmstb`) | yes (4 lists, e.g. `db845c`, `pixel_watch`) | yes (`db845c`) |
| `sock_release` | yes (20 lists, e.g. `amlogic`, `bcmstb`) | yes (13 lists, e.g. `db845c`, `desktop`) | yes (`db845c`) |
| `sock_wmalloc` | yes (`mtk`, `nvidia`, `qcom`) | yes (`qcom`) | **no** (exported) |
| `sprintf` | yes (23 lists, e.g. `amlogic`, `bcmstb`) | yes (17 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `timer_delete` | yes (21 lists, e.g. `amlogic`, `bcmstb`) | yes (16 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `timer_delete_sync` | yes (22 lists, e.g. `amlogic`, `bcmstb`) | yes (16 lists, e.g. `db845c`, `desktop`) | yes (`db845c`, `virtual_device`) |
| `timespec64_to_jiffies` | yes (`amlogic`, `qcom`) | yes (`qcom`, `xiaomi`) | **no** (exported) |
| `unregister_pernet_subsys` | yes (5 lists, e.g. `bcmstb`, `mtk`) | yes (5 lists, e.g. `mtk`, `pixel`) | **no** (exported (GPL only)) |

## Appendix B: symbol-by-symbol evidence (shipping branches)

Same method and meaning for `android14-6.1` at `fc6cc9bb3255` and `android15-6.6` at `ae01bac6d1d4`.

| Symbol | android14-6.1 | android15-6.6 |
| --- | --- | --- |
| `__inet_inherit_port` | **no** (exported (GPL only)) | **no** (exported (GPL only)) |
| `__kfree_skb` | yes (`galaxy`) | yes (`galaxy`) |
| `__sk_dst_check` | **no** (exported) | yes (`siengine`) |
| `__sk_receive_skb` | yes (5 lists, e.g. `bcmstb`, `mtk`) | yes (`mtk`) |
| `consume_skb` | yes (15 lists, e.g. `arg`, `bcmstb`) | yes (16 lists, e.g. `amlogic`, `db845c`) |
| `crypto_alloc_shash` | yes (16 lists, e.g. `arg`, `bcmstb`) | yes (14 lists, e.g. `amlogic`, `db845c`) |
| `crypto_shash_tfm_digest` | yes (6 lists, e.g. `bcmstb`, `fips140`) | yes (`fips140`, `mtk`, `mtktv`) |
| `current_time` | yes (`exynos`, `nothing`) | yes (4 lists, e.g. `amlogic`, `exynos`) |
| `dev_get_by_index_rcu` | yes (5 lists, e.g. `bcmstb`, `mtk`) | yes (`mtk`, `oplus`) |
| `dev_get_by_name` | yes (8 lists, e.g. `bcmstb`, `exynos`) | yes (10 lists, e.g. `amlogic`, `exynos`) |
| `dst_release` | yes (7 lists, e.g. `bcmstb`, `exynos`) | yes (4 lists, e.g. `exynos`, `mtk`) |
| `finish_wait` | yes (17 lists, e.g. `arg`, `bcmstb`) | yes (19 lists, e.g. `amlogic`, `db845c`) |
| `free_pages` | yes (15 lists, e.g. `arg`, `bcmstb`) | yes (13 lists, e.g. `amlogic`, `db845c`) |
| `get_random_bytes` | yes (17 lists, e.g. `arg`, `bcmstb`) | yes (18 lists, e.g. `amlogic`, `db845c`) |
| `icmp_err_convert` | **no** (exported) | **no** (exported) |
| `inet_accept` | **no** (exported) | **no** (exported) |
| `inet_add_protocol` | **no** (exported) | yes (`siengine`) |
| `inet_bind` | **no** (exported) | yes (`siengine`) |
| `inet_csk_clear_xmit_timers` | **no** (exported) | **no** (exported) |
| `inet_csk_clone_lock` | **no** (exported (GPL only)) | **no** (exported (GPL only)) |
| `inet_csk_complete_hashdance` | **no** (exported) | **no** (exported) |
| `inet_csk_destroy_sock` | **no** (exported) | **no** (exported) |
| `inet_csk_get_port` | yes (12 lists, e.g. `arg`, `bcmstb`) | yes (12 lists, e.g. `amlogic`, `db845c`) |
| `inet_csk_init_xmit_timers` | **no** (exported) | **no** (exported) |
| `inet_csk_listen_start` | **no** (exported (GPL only)) | **no** (exported (GPL only)) |
| `inet_csk_listen_stop` | **no** (exported (GPL only)) | **no** (exported (GPL only)) |
| `inet_csk_prepare_forced_close` | **no** (exported) | **no** (exported) |
| `inet_csk_reqsk_queue_drop` | **no** (exported) | **no** (exported) |
| `inet_csk_reqsk_queue_drop_and_put` | **no** (exported) | **no** (exported) |
| `inet_csk_reqsk_queue_hash_add` | **no** (exported (GPL only)) | **no** (exported (GPL only)) |
| `inet_csk_route_child_sock` | **no** (exported (GPL only)) | **no** (exported (GPL only)) |
| `inet_csk_route_req` | **no** (exported (GPL only)) | **no** (exported (GPL only)) |
| `inet_ctl_sock_create` | **no** (exported (GPL only)) | **no** (exported (GPL only)) |
| `inet_del_protocol` | **no** (exported) | yes (`siengine`) |
| `inet_ehash_locks_alloc` | **no** (exported (GPL only)) | **no** (exported (GPL only)) |
| `inet_ehash_nolisten` | **no** (exported (GPL only)) | **no** (exported (GPL only)) |
| `inet_getname` | **no** (exported) | **no** (exported) |
| `inet_hash_connect` | **no** (exported (GPL only)) | **no** (exported (GPL only)) |
| `inet_ioctl` | yes (`qcom`, `vivo`) | yes (`siengine`) |
| `inet_put_port` | **no** (exported) | **no** (exported) |
| `inet_register_protosw` | **no** (exported) | yes (`siengine`) |
| `inet_release` | **no** (exported) | yes (`siengine`) |
| `inet_reqsk_alloc` | **no** (exported) | **no** (exported) |
| `inet_sendmsg` | **no** (exported) | yes (`siengine`) |
| `inet_shutdown` | **no** (exported) | yes (`siengine`) |
| `inet_stream_connect` | **no** (exported) | **no** (exported) |
| `inet_twsk_put` | **no** (exported (GPL only)) | **no** (exported (GPL only)) |
| `inet_unregister_protosw` | **no** (exported) | yes (`siengine`) |
| `init_net` | yes (14 lists, e.g. `arg`, `bcmstb`) | yes (17 lists, e.g. `amlogic`, `db845c`) |
| `ip_build_and_send_pkt` | **no** (exported (GPL only)) | **no** (exported (GPL only)) |
| `ip_getsockopt` | **no** (exported) | yes (`siengine`) |
| `ip_mc_join_group` | yes (5 lists, e.g. `bcmstb`, `mtk`) | yes (`mtk`) |
| `ip_queue_xmit` | yes (5 lists, e.g. `bcmstb`, `mtk`) | yes (`mtk`) |
| `ip_route_output_flow` | yes (6 lists, e.g. `bcmstb`, `exynos`) | yes (`exynos`, `mtk`, `pixel_watch`) |
| `ip_send_check` | yes (9 lists, e.g. `arg`, `bcmstb`) | yes (`exynos`, `mtk`, `pixel`) |
| `ip_setsockopt` | **no** (exported) | yes (`siengine`) |
| `jiffies` | yes (19 lists, e.g. `arg`, `bcmstb`) | yes (20 lists, e.g. `amlogic`, `db845c`) |
| `jiffies_to_msecs` | yes (17 lists, e.g. `arg`, `bcmstb`) | yes (16 lists, e.g. `amlogic`, `db845c`) |
| `jiffies_to_timespec64` | **no** (exported) | yes (`nvidia`) |
| `kfree` | yes (21 lists, e.g. `arg`, `bcmstb`) | yes (21 lists, e.g. `amlogic`, `db845c`) |
| `kmem_cache_destroy` | yes (17 lists, e.g. `arg`, `bcmstb`) | yes (17 lists, e.g. `amlogic`, `db845c`) |
| `kmem_cache_free` | yes (17 lists, e.g. `arg`, `bcmstb`) | yes (17 lists, e.g. `amlogic`, `db845c`) |
| `memcmp` | yes (14 lists, e.g. `arg`, `bcmstb`) | yes (15 lists, e.g. `amlogic`, `db845c`) |
| `memcpy` | yes (20 lists, e.g. `arg`, `bcmstb`) | yes (20 lists, e.g. `amlogic`, `db845c`) |
| `memset` | yes (20 lists, e.g. `arg`, `bcmstb`) | yes (20 lists, e.g. `amlogic`, `db845c`) |
| `mod_timer` | yes (17 lists, e.g. `arg`, `bcmstb`) | yes (18 lists, e.g. `amlogic`, `db845c`) |
| `nf_register_net_hook` | yes (`oplus`) | yes (`oplus`) |
| `nf_unregister_net_hook` | yes (`oplus`) | yes (`oplus`) |
| `prepare_to_wait` | yes (6 lists, e.g. `bcmstb`, `pixel`) | yes (6 lists, e.g. `lenovo`, `mtk`) |
| `proto_register` | yes (8 lists, e.g. `arg`, `bcmstb`) | yes (8 lists, e.g. `amlogic`, `db845c`) |
| `proto_unregister` | yes (8 lists, e.g. `arg`, `bcmstb`) | yes (8 lists, e.g. `amlogic`, `db845c`) |
| `pskb_expand_head` | yes (13 lists, e.g. `arg`, `bcmstb`) | yes (13 lists, e.g. `amlogic`, `db845c`) |
| `register_pernet_subsys` | yes (6 lists, e.g. `bcmstb`, `mtk`) | yes (`mtk`, `pixel`, `xiaomi_xring`) |
| `release_sock` | yes (8 lists, e.g. `arg`, `bcmstb`) | yes (9 lists, e.g. `amlogic`, `db845c`) |
| `rtnl_lock` | yes (16 lists, e.g. `arg`, `bcmstb`) | yes (17 lists, e.g. `amlogic`, `db845c`) |
| `rtnl_unlock` | yes (16 lists, e.g. `arg`, `bcmstb`) | yes (17 lists, e.g. `amlogic`, `db845c`) |
| `schedule_timeout` | yes (16 lists, e.g. `arg`, `bcmstb`) | yes (18 lists, e.g. `amlogic`, `db845c`) |
| `security_inet_conn_request` | **no** (exported) | **no** (exported) |
| `security_skb_classify_flow` | **no** (exported) | **no** (exported) |
| `sk_error_report` | yes (8 lists, e.g. `arg`, `bcmstb`) | yes (6 lists, e.g. `db845c`, `mtk`) |
| `sk_reset_timer` | yes (5 lists, e.g. `bcmstb`, `mtk`) | yes (`mtk`) |
| `sk_setup_caps` | yes (5 lists, e.g. `bcmstb`, `mtk`) | yes (`mtk`) |
| `sk_stop_timer` | yes (5 lists, e.g. `bcmstb`, `mtk`) | yes (`mtk`) |
| `sk_stream_wait_close` | **no** (exported) | **no** (exported) |
| `sk_stream_wait_connect` | **no** (exported) | **no** (exported) |
| `sk_wait_data` | **no** (exported) | **no** (exported) |
| `skb_checksum` | yes (`pixel`, `qcom`, `vivo`) | yes (`pixel`, `pixel_watch`) |
| `skb_clone` | yes (13 lists, e.g. `arg`, `bcmstb`) | yes (14 lists, e.g. `amlogic`, `db845c`) |
| `skb_copy` | yes (13 lists, e.g. `arg`, `bcmstb`) | yes (14 lists, e.g. `amlogic`, `db845c`) |
| `skb_dequeue` | yes (13 lists, e.g. `arg`, `bcmstb`) | yes (16 lists, e.g. `amlogic`, `db845c`) |
| `skb_push` | yes (14 lists, e.g. `arg`, `bcmstb`) | yes (15 lists, e.g. `amlogic`, `db845c`) |
| `skb_put` | yes (16 lists, e.g. `arg`, `bcmstb`) | yes (18 lists, e.g. `amlogic`, `db845c`) |
| `skb_queue_tail` | yes (13 lists, e.g. `arg`, `bcmstb`) | yes (16 lists, e.g. `amlogic`, `db845c`) |
| `skb_set_owner_w` | yes (8 lists, e.g. `arg`, `bcmstb`) | yes (5 lists, e.g. `db845c`, `mtk`) |
| `skb_trim` | yes (13 lists, e.g. `arg`, `bcmstb`) | yes (15 lists, e.g. `amlogic`, `db845c`) |
| `skb_unlink` | yes (6 lists, e.g. `arg`, `bcmstb`) | yes (5 lists, e.g. `mtk`, `mtktv`) |
| `sock_common_getsockopt` | yes (5 lists, e.g. `bcmstb`, `mtk`) | yes (`mtk`) |
| `sock_common_recvmsg` | yes (5 lists, e.g. `bcmstb`, `mtk`) | yes (`mtk`) |
| `sock_common_setsockopt` | yes (5 lists, e.g. `bcmstb`, `mtk`) | yes (`mtk`) |
| `sock_create` | yes (`qcom`) | **no** (exported) |
| `sock_no_mmap` | yes (8 lists, e.g. `arg`, `bcmstb`) | yes (7 lists, e.g. `amlogic`, `db845c`) |
| `sock_no_socketpair` | yes (8 lists, e.g. `arg`, `bcmstb`) | yes (8 lists, e.g. `amlogic`, `db845c`) |
| `sock_release` | yes (14 lists, e.g. `arg`, `bcmstb`) | yes (14 lists, e.g. `amlogic`, `db845c`) |
| `sock_wmalloc` | yes (5 lists, e.g. `bcmstb`, `mtk`) | yes (`mtk`) |
| `sprintf` | yes (18 lists, e.g. `arg`, `bcmstb`) | yes (19 lists, e.g. `amlogic`, `db845c`) |
| `timer_delete` | **no** (not exported) | yes (16 lists, e.g. `amlogic`, `db845c`) |
| `timer_delete_sync` | **no** (not exported) | yes (17 lists, e.g. `amlogic`, `db845c`) |
| `timespec64_to_jiffies` | yes (4 lists, e.g. `imx`, `meizu`) | yes (`amlogic`) |
| `unregister_pernet_subsys` | yes (6 lists, e.g. `bcmstb`, `mtk`) | yes (`mtk`, `pixel`, `xiaomi_xring`) |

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
12. [A12] Android Open Source Project, Kleaf `abi/flatten_symbol_list.py` (how KMI symbol lists are parsed): <https://android.googlesource.com/kernel/build/+/refs/heads/main/abi/flatten_symbol_list.py>
13. [A13] ACK `android15-6.6` `BUILD.bazel` at `ae01bac6d1d4` (the symbol lists wired into the KMI): <https://android.googlesource.com/kernel/common/+/ae01bac6d1d443381b039cd00c15a94501dd6c94/BUILD.bazel>
14. [A14] Linux net-next 7.3.0-rc5 (snapshot `45ad84d2800e`), `security/selinux/hooks.c`, `socket_type_to_security_class()` (local checkout in the GMTP repository; mainline: <https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/security/selinux/hooks.c>)
15. [A15] AOSP platform SELinux policy: <https://android.googlesource.com/platform/system/sepolicy/+/refs/heads/main/private/app.te> and <https://android.googlesource.com/platform/system/sepolicy/+/refs/heads/main/private/app_neverallows.te>
16. [A16] Android Developers, `VpnService`: <https://developer.android.com/reference/android/net/VpnService>
17. [A17] Linux kernel documentation, Linux kernel licensing rules (module licensing and `EXPORT_SYMBOL_GPL`): <https://docs.kernel.org/process/license-rules.html>
18. [A18] ACK `android17-6.18` `include/net/ip.h` (`EXPORT_IPV6_MOD`) at `091228410b89`: <https://android.googlesource.com/kernel/common/+/091228410b89fcdba93e3dad33917ca0987e1e12/include/net/ip.h>
