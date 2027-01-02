<!--
Archived research note. Imported on 2027-01-02 from the former
/workspace/gmtp-cto working folder (snapshot archived at
s3://bot-gmtp-957069781364/workspace/archive/gmtp-cto-2027-01-02/).
-->

> **Archive note (imported 2027-01-02).** This is a research note written for the MedXVR integration by the former GMTP-CTO bot, recovered from the old `/workspace/gmtp-cto` folder. The note itself carries no date; it analyses `leandromsales/gmtp` `origin/main` `ab013de4e2` (27 November 2026) and cites PR #55 at `79a20a1dfc`, which was still unmerged then. It is kept as a snapshot for the per-socket negotiation discussion in issue [#186](https://github.com/leandromsales/gmtp/issues/186). It was not updated to the current `main`. The MedXVR integration documents themselves live in the MedXVR repository; see [docs/integrations/medxvr.md](../integrations/medxvr.md). The text below is the original note, unchanged.

# GMTP as a selectable MedXVR transport: what exists, what could become negotiable

Read-only analysis of gmtp `origin/main` (`ab013de4e2`), for MedXVR's move to a pluggable-transport Unity framework (UDP/KCP plus GMTP). No GMTP code was changed and nothing was posted to GitHub.

**Design rule under test (Leandro).** Any GMTP change must be negotiable per socket: the application sets it at socket creation (`setsockopt` or similar), it is carried in the connection-request packet (REQUEST/REGISTER), and it is stored per socket. It must not be static, compiled-in behaviour.

**Evidence tags.**
- **[CODE]** read from source, with `file:line` on main.
- **[RUN]** observed by compiling the uapi header on x86_64 GCC (little-endian) or from existing DCE simulator logs.
- **[THESIS]** from the thesis TeX in `docs/master-wendell/dissertacao/tex/`.
- **[INF]** my inference, not shown by code or a run.

**PR #55** is `fix/relay-stale-entry-elect-reset` (`79a20a1dfc`), unmerged. I cite it where it touches the area.

**Paths.** `K/` = `gmtp/common/net/gmtp/` (shared by the host kernel and the DCE libos build). `H/` = `gmtp/host/net/gmtp/`. `U/` = `linux/patches/host-linux-net-next-latest/include/uapi/linux/gmtp.h`. `ipv4.c`, `proto.c` and `gmtp.h` exist as separate copies under `H/` and `gmtp/ns3/net/gmtp/`. Most other files under `H/` are symlinks to `K/` (`gmtp/AGENTS.md`, repo `AGENTS.md:22`).

**Effort scale.** S = a few days, one kernel file plus a uapi line. M = 1 to 3 weeks, several files, DCE/W-VM regression runs. L = more than 3 weeks, new protocol machinery or a new code base. These are my estimates for one engineer who knows the code [INF].

**Risk axes.** Thesis compatibility, relays (GMTP-Inter), kernel (host and ns3 trees, uapi), and the PR #55 areas.

---

## Part A. Question 1: is selectable congestion control already there?

1. **Verdict: partly true.** A sockopt exists and its value travels on the wire, but only server to relay, only in the reply, and nothing at the client or end host reads it. It is not negotiated.
   - Name and value: `setsockopt(fd, SOL_GMTP=300, GMTP_SOCKOPT_UCC_TYPE=13, &val, 4)` [CODE `K/sockopt.c:75-81`, `U:350-372`]. Values: `GMTP_DELAY_UCC=0`, `GMTP_MEDIA_ADAPT_UCC=1`, `GMTP_MAX_UCC_TYPES=2` [CODE `U:350-355`].
   - The handler accepts any `val > 0` and casts it to the enum. There is no `< GMTP_MAX_UCC_TYPES` check [CODE `sockopt.c:77-78`]. Value 0 is rejected, so delay mode can only be the implicit default.
   - There is no `getsockopt` for it: the get switch has no `UCC_TYPE` case and returns `-ENOPROTOOPT` [CODE `sockopt.c:175-209`]. The thesis lists it as "set or query, currently not used" [THESIS `postextual.tex:180`].
   - No application in the repo calls it. The gst plugin sets only `FLOWNAME` and `MAX_TX_RATE` [CODE `app/gstreamer/gst-plugin-gmtp/src/gstgmtp.c:190-197`]. The ns-3 apps set `FLOWNAME` and `MEDIA_RATE` [CODE `app/ns-3-dce/gmtp/gmtp-server.cc:36-39`].

2. **Scope: per socket, set on the listener, not global.**
   - It is stored in `gp->tx_ucc_type`, never assigned in `gmtp_init_sock`, so the zero-filled socket means delay [CODE `H/proto.c:557-609`; `PR #55` `output.c` comment confirms "the default is GMTP_DELAY_UCC"].
   - At `conn_request` the listener's value is copied into the request sock (`greq->tx_ucc_type = gp->tx_ucc_type`, `H/ipv4.c:1104`; field in `gmtp_request_sock`, `linux/.../include/linux/gmtp.h:114-125`).
   - `gmtp_create_openreq_child` does not copy it to the child (`K/minisocks.c:63-100` copies flowname, iss, gss, isr, gsr). The accepted socket gets the listener's value through `inet_csk_clone_lock` [INF].

3. **Carried on the wire: in REGISTER_REPLY (and the relay's re-built reply), not in REQUEST or REGISTER.**
   - The field is `ucc_type:2` in the 2-byte REGISTER_REPLY variable header (`U:167-173`). The server fills it from the request sock (`K/output.c:266`) or from the socket in the open-state reply (`K/output.c:302`).
   - A relay reads it into the per-flow entry and builds its congestion function from it (`K/gmtp-inter/input-inter.c:422-423`, `ucc.c:189-205`). Relays re-emit it downstream (`gmtp-inter/build.c:222`).
   - I found no read of `ucc_type` in the client path (`K/input.c`), so a client never adopts or checks it [CODE: the only readers are `input-inter.c:422` and the relay build function].
   - ROUTE_NOTIFY has the same `ucc_type:2` field (`U:182-188`) but nothing sets it [CODE: no assignment].
   - So direction is server-dictated, and a client cannot request or refuse a mode.

4. **What each value does today.**
   - **Delay (0):** the sender paces with a token bucket at `min(tx_max_rate, tx_ucc_rate)` [CODE `K/output.c:855-894`]. `tx_ucc_rate` is lowered from the `transm_r` in ACK/FEEDBACK packets sent by receivers (`K/input.c:493-521`). A relay applies `gmtp_inter_delay_cc` per flow (`gmtp-inter/ucc.c:226-293`).
   - **Media-adapt (1):** the relay function `gmtp_inter_media_adapt_cc` trims the payload to 80/40/20 % when the relay's rate is below the incoming rate (`ucc.c:295-330`). The sender-side `gmtp_media_adapt_cc` is only called from the dead loop in `gmtp_sendmsg` (`H/proto.c:1079-1125, 1157`).
   - **Warning:** pacing is skipped whenever `tx_ucc_type != GMTP_DELAY_UCC` (`output.c:864-866`). On a host with no relay, setting type 1 only removes the sender's pacing.

5. **Algorithms that exist.**
   1. UCC delay mode, as above. Relay side is derived from RCP in the thesis [THESIS `fundamentacao.tex:445-516`]; the relay equation timer is `ucc.c:20-187`.
   2. UCC media-adapt, relay only, as above.
   3. GMTP-MCC: a receiver-side TFRC/TFMCC equation (`K/mcc/mcc_equation.c`, 713 lines, plus `mcc_input.c`, `packet_history.c`, `loss_interval.c`). It runs when the socket role is REPORTER or CLIENT_RELAY (`K/input.c:337-341, 583-584`) and is not selectable. It is not an `ucc_type` value [CODE]. The thesis describes it as an adaptation of TFMCC [THESIS `fundamentacao.tex:520-567`].
   4. Nothing else in code or thesis: no loss-based, BBR-like or window-based mode. There is no algorithm registry; selection is a `switch` in `ucc.c:192-202`.
   - Side finding: `K/mcc/mcc_input.c:191` computes the first payload size as `skb->len - hdrlen * 4`, while `:208` uses `hdrlen` in bytes. A leftover from the words-to-bytes fix [CODE].

6. **Room for more algorithms.** The field is 2 bits, so two more values (2 and 3) fit without a wire change [CODE `U:167-169`]. The same byte has 6 unused bits [CODE: bitfield `:2` in a `__u8`]. Old receivers read only `:2`.

7. **Against the design rule.** Per socket: yes. Set at creation: yes (listener only). Carried in the request packet: no, in the reply. Negotiated: no. To meet the rule: add a requested-mode field in the REQUEST/REGISTER fixed header (see Part D), have `conn_request` clamp it to what the listener allows, copy it to the child (`minisocks.c:83` area), echo the chosen value in REGISTER_REPLY (already there), make the client read it, validate the range, add a `getsockopt`. Effort **S to M**. Risk: low for thesis (field already exists in the reply), medium for relays (they regenerate the reply from the stored entry), medium for PR #55 (it edits `conn_request`'s neighbours in `ipv4.c` and the relay request path).

---

## Part B. Question 2: each MedXVR need

Format per item: **Today** / **As a per-socket negotiated parameter** / **Effort** / **Risk**.

8. **(a) Subscribers sending upstream on the same connection.**
   - **Today: not tested, mechanically possible.** `gmtp_sendmsg` does not check the role. A DATA from a client reaches the server child, which queues it for `recv` through the same 4-tuple demux (`K/input.c:566-590`, `H/ipv4.c:910-919`) [CODE]. No sample, test or sim run does it. Downstream-only today: the server child does not feed MCC or send ACKs for client DATA (only CLIENT_RELAY/REPORTER roles do, `input.c:583-584`), so the upstream direction has no rate feedback [CODE].
   - **Real risk:** the relay hook treats any DATA for a known flowname as downstream media (`gmtp-inter.c:189-215`, `input-inter.c:692-742`, no direction check). On a relay-enabled host that holds a flow entry (see item 26), upstream DATA can be rewritten to the first client in the entry [INF from CODE]. See also the earlier answers file, Q10 and Q14.
   - **Negotiation:** a "bidirectional" bit in the REQUEST fixed header, echoed in REGISTER_REPLY, stored per socket. Relays would need to pass upstream traffic untouched, either by a new packet type (types 21 to 31 are free; unknown types are dropped fail-closed by old kernels, `K/input.c:775`) or by a direction flag.
   - **Effort:** S to verify and test the current path. M for a flag plus relay bypass plus reverse-direction feedback.
   - **Risk:** thesis medium (upstream is not in the spec); relays high until the hook is direction-aware; kernel low; PR #55 low.

9. **(b) In-kernel fan-out to many subscribers.**
   - **Today: infrastructure exists, the send path is dead and unsafe.** `server_hashtable` holds one entry per flowname with a list of relay entries whose `sk` is the server's accepted socket (`K/hash/hash_server.c:60-95`, filled from ROUTE_NOTIFY at `K/input.c:427`). The loop that would use it is commented out and broken (`H/proto.c:1138-1172`; it `kmalloc`s a "msghdr", passes `len` not `nlen`, and `kfree`s the caller's `msg`) [CODE].
   - Direct clients register through ROUTE_NOTIFY after auto-promotion (`K/input.c:329-333`), so they would appear in that list too [INF].
   - **Negotiation:** fan-out is sender-local, so no wire field is needed. A per-socket `GMTP_SOCKOPT_FANOUT` (set on the listener, stored on each child) is enough. Rewrite the loop to clone the skb per target socket, call `gmtp_write_xmit` on each, skip `GMTP_DELEGATED` children, and hold a reference on `r->sk`.
   - **Effort:** M. Needs locking against the softirq that edits the relay list, socket lifetime handling (server entry is deleted only on close, `input.c:87`), per-target pacing, and a DCE regression. It still costs N unicast copies on the wire, so it saves syscalls, not bandwidth.
   - **Risk:** thesis low (the thesis says the server sends the same packet to every relay through a connection pool, `implementacao.tex:599`); relays low; kernel medium (locking); PR #55 medium (client/server table ownership changes in the same hash code).

10. **(c) The app choosing or learning the multicast group.**
    - **Today: neither.** The group is allocated by a relay from 239.192.0.0/14 (`gmtp-inter.c:55-84`) when the first REQUEST for a flow arrives (`input-inter.c:59-70`) and sent to the client in REQUESTNOTIFY (`U:190-209`). The client stores it in `client_entry->channel_addr/port` and joins it (`K/input.c:289-293`). No sockopt exposes it [CODE]. The app cannot choose.
    - **Learning (per-socket, local):** a read-only `GMTP_SOCKOPT_GET_CHANNEL` returning address and port from the client entry. No wire change.
    - **Choosing:** needs a requested-group field the relay honours. The relay already told clients the group in a WAIT REQUESTNOTIFY before the REGISTER_REPLY returns, so a publisher-chosen group arrives too late in the current ordering. Alternative: a publisher-side multicast send mode with no relay, which does not exist.
    - **Effort:** learn S; choose L.
    - **Risk:** thesis high for choose (breaks the REQUEST/REQUESTNOTIFY ordering); relays high; kernel medium; PR #55 medium (it deferred the multicast join, `input.c:231-317` in the PR).

11. **(d) Payloads over 1400 bytes with in-protocol fragmentation.**
    - **Today: no.** `send` returns `-EMSGSIZE` above `gp->mss` (`H/proto.c:1023-1024`); `mss = pmtu - 20 - 36` = 1444 on MTU 1500 (`K/output.c:173-190`). The DATA header is 40 bytes, so an MSS-sized send is 4 bytes over the MTU [RUN header size 36 + 4; arithmetic]. There is no fragment id, offset or flag in any header (`U:94-96`).
    - **Negotiation:** a "fragmentation supported" bit in the REQUEST fixed header, echoed in the reply, plus either a new FRAGMENT packet type (fail-closed on old kernels) or a fragment sub-header in DATA. Do not extend the DATA variable header: old receivers accept a longer `hdrlen` and strip the extra bytes silently (`K/input.c:31-35, 782`), delivering fragments as separate datagrams.
    - Receive side needs a reassembly queue behind `gmtp_recvmsg`, which has datagram semantics (`H/proto.c:908-1010`). Relays buffer and may trim per packet (`ucc.c:295-330`).
    - **Cheaper route:** fragment at the Unity adapter (cap each GMTP send at 1400) with no protocol change [INF].
    - **Effort:** adapter-level S; protocol-level L.
    - **Risk:** thesis medium; relays high (per-packet buffering and trimming); kernel high; PR #55 low.

12. **(e) Optional reliability and ordered or unordered delivery.**
    - **Today: none.** DATA is transmitted once; a local transmit error is counted as sent (`K/output.c:806-836`). Pieces that exist: a per-DATA `seq` (`output.c:101`), an ACK that carries the greatest received sequence in `seq` plus `orig_tstamp` (`output.c:124-127`), an RTT estimator (`input.c:502-504`), and a retransmit timer used for control packets only (`timer.c:59-92`). The DATAPULL, MEDIADESC and RELAYQUERY types are names in `proto.c` only [CODE]. Delivery order is arrival order: `recvmsg` takes the head of the receive queue, with no reorder or duplicate detection for plain sockets (`input.c:566-590`; `mcc_rx_hist_duplicate` is only for MCC roles).
    - **Negotiation:** a mode field (unreliable, reliable-unordered, reliable-ordered) in the REQUEST fixed header, echoed and stored per socket, with the sender keeping an unacked window and the receiver sending range or NACK feedback.
    - Reliability over a relay's multicast last hop is not defined by the thesis. Limit it to unicast legs, or to client-to-reporter NACKs.
    - **Effort:** ordered-with-late-drop M; reliable L.
    - **Risk:** thesis high; relays high (multicast fan-out versus per-receiver retransmit); kernel high; PR #55 medium (it changes the `packet_sent` counters and the transmit path, `output.c:756-835`).
    - **Recommendation:** keep GMTP unreliable for state, and carry reliable control on the framework's own reliable channel [INF].

13. **(f) Multiple logical channels on one socket.**
    - **Today: no.** One flowname per socket; there is no channel or stream field in the header. Channels today means one socket per channel with a distinct flowname, which also gives each its own relay entry and multicast group.
    - **Negotiation:** a channel id in a spare fixed-header byte (byte 1 and bytes 10 to 11 are padding, items 39 and 42) or in a new DATA sub-header; the channel count and per-channel mode negotiated in the REQUEST. The receive API needs per-channel queues and a `cmsg`.
    - **Effort:** L; it depends on item 12 for a reliable channel.
    - **Risk:** thesis high; relays medium (they key on flowname only); kernel high; PR #55 low.
    - **Note:** with several client sockets of the same flowname on one host, main can free another socket's client record on close (`K/input.c:85`); PR #55 fixes that (`hash_client.c:90-164`). Use distinct flownames per channel on main.

14. **(g) Configurable connect timeout and keepalive.**
    - **Connect timeout today:** per-socket `icsk_syn_retries = GMTP_SYN_RETRIES` = `2 * TCP_SYN_RETRIES` = 12, set in `gmtp_init_sock` (`H/proto.c:570`, `H/gmtp.h:106`), initial RTO 200 ms doubling to 64 s (`gmtp.h:102-103`, `K/timer.c:34-52, 85-89`). That is about 5 minutes before `ETIMEDOUT` [INF, computed from the constants]. There is no sockopt. `SO_SNDTIMEO` bounds a blocking connect only [INF]. The first four REQUESTs are forced to TTL 1 and the fifth is rewritten to a REGISTER (auto-promotion), so a server behind a router with no relay is reached after about 3 s (`H/ipv4.c:1377-1431`; see the earlier answers, Q7).
    - **Keepalive today:** `SO_KEEPALIVE` does nothing (`gmtp_prot` has no `.keepalive`, `H/ipv4.c:1256-1269`) [CODE]. A client in OPEN with MCC role sends ACKs at an adaptive interval of at least 1 s, and after 4 s without data (`GMTP_ACK_TIMEOUT`) sends ELECT_RESPONSE AUTO rather than closing (`K/timer.c:192-215`). The server-side check is a stub: `gmtp_server_ackrcv_timer` only re-arms the timer, with a "TODO disconnect dead relays" (`timer.c:183-189`) [CODE].
    - **Negotiation:** per-socket `SYN_RETRIES`, `RTO_INIT` and `ACK_TIMEOUT` sockopts are local (no wire change). A keepalive interval negotiated in the REQUEST (one spare byte, 100 ms units) lets the server child run a real dead-peer timer from ACK arrival time.
    - **Effort:** local knobs S; negotiated keepalive plus server-side detection M.
    - **Risk:** thesis low; relays low (keepalive is endpoint to endpoint; a relay's ACK handling is separate); kernel low; PR #55 low (it only guards `gp->myself == NULL` in the ACK timer, `timer.c:200-205`).

15. **(h) Flowname rules.**
    - **Today:** 16 raw bytes, default all zero (`H/proto.c:575`), carried in every header (`K/output.c:97`). The listener only compares it with its own (`H/ipv4.c:1106`), then copies its own value into the request sock (`:1109`), and the child takes it from there (`K/minisocks.c:83`). Setsockopt accepts 4 to 16 bytes (`sockopt.c:16-37, 48-49`). The kernel has an MD5 helper (`H/proto.c:281-303`) used only for relay ids (`:398-403`); MD5("host:port") for flownames is spec only [THESIS `fundamentacao.tex:213-215`].
    - **Negotiable or derived: yes, cheaply.** The client's flowname is already in the REQUEST. A per-listener "accept any" flag would copy `gh->flowname` into the request sock instead of comparing, and the child adopts it with no wire change. A derived default is a one-call use of `gmtp_build_md5` when the field is unset. A server-assigned flowname would come back in the REGISTER_REPLY, which already carries it (`output.c:264`).
    - The client table is keyed by flowname at `connect()`, before the reply, so re-keying after the reply touches the code PR #55 rewrites (`gmtp_client_table_add_self` / `del_self`).
    - **Effort:** accept-any and MD5 default S; server-assigned with re-keying M.
    - **Risk:** thesis low (MD5 is the spec); relays medium (a relay entry is created at REQUEST time under the client's flowname); kernel low; PR #55 high for re-keying.

16. **(i) A user-space implementation for Android/Quest.**
    - **Today: none in the repo.** Everything under `app/` is either an application on the kernel socket API (ns-3/DCE C++ apps, `gstgmtp.c`, `client.py`/`server.py`/`gmtp.py` which only wrap constants) or a sim harness. The protocol exists only as kernel C: about 6,450 lines of core (`K/*.c`, `K/hash/*.c`, `H/ipv4.c`, `H/proto.c`), 1,600 of MCC (`K/mcc/*.c`) and 3,200 in the relay (`K/gmtp-inter/*.c`) [CODE, counted with `wc -l`]. `AGENTS.md:22` says not to implement the protocol inside `tools/gstreamer` and not to replace the ns-3 library with LKL.
    - **What can be reused:**
      1. The uapi header and the compiled wire layout (Part C, items 38 to 44). It is the real spec, and it differs from the thesis diagram.
      2. The state machine and builders in `K/input.c:201-361, 643-748` and `K/output.c`.
      3. The MCC equation and table (`K/mcc/mcc_equation.c`) and `app/python/mcc.py` as a calculator prototype.
      4. The DCE scenarios and `a2L2` logs as behaviour and trace references (`app/ns-3-dce/gmtp/*.cc`).
      5. `app/tests/gmtp_hdr_test.c`, but its packet-type constants are stale (it uses DATA=1, REGISTER_REPLY=7, ROUTE_NOTIFY=8, INVALID=16; the enum has 8, 4, 5, 21; `gmtp_hdr_test.c:7-10` versus `U:258-284`).
    - **Options.**
      - **U1, GMTP-over-UDP userspace endpoint.** Wire-compatible subset: REQUEST, REGISTER_REPLY, ROUTE_NOTIFY, DATA, ACK, CLOSE, RESET, honouring the delay-UCC rate; no relay, no MCC. Estimated 2,000 to 3,000 lines plus an interop harness, against about 8,000 lines of kernel code that implement the full protocol [INF]. Android apps cannot open `SOCK_RAW` IP protocol 254 without root [INF], and consumer NAT routers typically drop unknown IP protocols [INF], so UDP encapsulation is required. Kernel GMTP peers do not speak UDP-encapsulated GMTP, so a Linux publisher needs either a gateway process or a kernel encapsulation change (neither exists). **Effort L** (kernel-side encapsulation or gateway M extra).
      - **U2, run the kernel code in userspace through libos.** The repo builds `liblinux.so` (Linux 5.10.47 NUSE tree) only for ns-3/DCE (`app/ns-3-dce/README.md:3-16`). There is no standalone launcher. Porting it to Quest ARM64 is unproven, and linking kernel code brings GPL obligations [INF]. **Effort XL, not recommended.**
      - **U3, no GMTP on headsets.** Headsets use UDP/KCP; GMTP is used between Linux hosts or behind a gateway. **Effort S for the adapter selection logic.** This matches "UDP/KCP plus GMTP selectable" [INF].
    - **Risk:** thesis medium (a UDP encapsulation is outside the spec); relays high (a relay is in-kernel netfilter and cannot run on a headset); kernel low for U1/U3; PR #55 none.

---

## Part C. Question 3: inventory of sockopts, parameters and header fields

### C1. Every GMTP sockopt (level `SOL_GMTP` = 300)

Carried = appears in a packet header of a connection-setup packet (REQUEST, REGISTER, REGISTER_REPLY, REQUESTNOTIFY, ROUTE_NOTIFY). Source: `K/sockopt.c:39-116, 158-216`, enum `U:358-372`.

17. `GMTP_SOCKOPT_FLOWNAME` (1). Set (4 to 16 bytes) and get. **Carried:** yes, in every packet's fixed header, including REQUEST. The listener compares it (`ipv4.c:1106`).
18. `GMTP_SOCKOPT_MEDIA_RATE` (2). Set (`val > 0`) and get. **Carried:** yes, as `transm_r` in every packet's fixed header, including REQUEST (`output.c:99`) and REGISTER_REPLY (`:262`). The listener never reads it from REQUEST. A relay stores the reply's value in the flow entry (`input-inter.c:419-420`). Locally it floors the rate cut at one quarter (`input.c:507-512`).
19. `GMTP_SOCKOPT_MAX_TX_RATE` (3). Set (`val > 0`, also sets `tx_ucc_rate`) and get. **Local only.**
20. `GMTP_SOCKOPT_UCC_TX_RATE` (4). Get only; set returns `-ENOPROTOOPT`. **Local:** learned from the `transm_r` of ACK/FEEDBACK (`input.c:520`).
21. `GMTP_SOCKOPT_GET_CUR_MSS` (5). Get only. **Local:** derived from path MTU (`output.c:173-190`).
22. `GMTP_SOCKOPT_SERVER_RTT` (6). Enum only; neither set nor get is implemented (`-ENOPROTOOPT`). RTT is carried in the fixed header's 12-bit `server_rtt` (`output.c:94-95`), not through this option.
23. `GMTP_SOCKOPT_SERVER_TIMEWAIT` (7). Set only on a socket whose role is SERVER, otherwise `-EOPNOTSUPP` (`sockopt.c:83-89`), so it cannot be set on the listener. Get works. **Local only.**
24. `GMTP_SOCKOPT_PULL` (8). Enum only; not handled. The header's `pull` bit is never set or read [CODE: no references].
25. `GMTP_SOCKOPT_ROLE_RELAY` (9). Set and get. **Local socket role.** The role is visible on the wire only indirectly (REGISTER from a relay, relay-built packets with the `relay` bit).
26. `GMTP_SOCKOPT_RELAY_ENABLED` (10). Set (needs role RELAY) and get. **Host-global flag** (`gmtp_info->relay_enabled`), no capability check, local only.
27. `GMTP_SOCKOPT_NDP_RCV` (11). Get only counter. **Local.**
28. `GMTP_SOCKOPT_NDP_SENT` (12). Get only counter. **Local.**
29. `GMTP_SOCKOPT_UCC_TYPE` (13). Set only (`val > 0`, no upper bound). **Carried:** in REGISTER_REPLY `ucc_type:2` only (Part A, item 3).

Everything else at `SOL_SOCKET` or `SOL_IP` goes to the generic stack (`sockopt.c:125-130`). `SO_REUSEADDR`, `SO_BINDTODEVICE` and `SO_SNDTIMEO` therefore work generically.

### C2. Parameters that are not sockopts

30. **Connect retries:** per-socket field `icsk_syn_retries` = 12, set in `gmtp_init_sock`; no sockopt (`H/proto.c:570`, `H/gmtp.h:106`).
31. **Timers (compile-time):** `GMTP_TIMEOUT_INIT` = 200 ms, `GMTP_RTO_MAX` = 64 s, `GMTP_TIMEWAIT_LEN` = 60 s, `GMTP_ACK_INTERVAL` = 1 s, `GMTP_ACK_TIMEOUT` = 4 s, `GMTP_DEFAULT_RTT` = 64 ms (`H/gmtp.h:76, 102-110`; `K/gmtp_compat.h:37`).
32. **MSS:** default 520 (`gmtp.h:74`); per-socket `gp->mss` after the handshake. The comment above the define says 536 (`gmtp.h:72`) [CODE inconsistency].
33. **Reporter proportion:** `GMTP_REPORTER_DEFAULT_PROPORTION` = 6, applied as `kreporter` = 5 in the relay (`U:12`, `gmtp-inter.c:415`). Host-global.
34. **Relay enable:** host-global, default 1 on built-in `CONFIG_GMTP_INTER` (item 26; see the earlier answers, Q14, which marks the real-kernel default UNVERIFIED).
35. **Module parameters:** `thash_entries`, `ghash_entries` (read-only, boot time) (`H/proto.c:1245, 1360`). There are no sysctls or debugfs entries [CODE: grep found none].
36. **Relay multicast pool:** 239.192.0.0/14 allocator (`gmtp-inter.c:55-84`), not configurable by sockopt.
37. **Fixed constants in the wire format:** `GMTP_VERSION` = 1, `GMTP_FLOWNAME_LEN` = 16, `GMTP_RELAY_ID_LEN` = 16, `GMTP_MAX_RELAY_NUM` = 69 (`U:6-31`).

### C3. Header fields in the connection-setup packets (the negotiation room)

**Fixed header, 36 bytes, in every packet.** Byte layout from a compiled dump on x86_64 GCC little-endian [RUN]. The thesis diagram (a 32-byte layout) does not match it.

38. **Byte 0:** `version` bits 0 to 1, `type` bits 2 to 6, **bit 7 unused**.
39. **Byte 1:** **unused (padding)**, always zero when sent (`gmtp_zeroed_hdr` memsets the header, `linux/patches/host-linux-net-next-latest/include/linux/gmtp.h:285-290`).
40. **Bytes 2 to 3:** `hdrlen` (11 bits, **host byte order**, not network order) and **5 unused bits** (byte 3 bits 3 to 7).
41. **Bytes 4 to 5:** `server_rtt` (12 bits, host order), `pull` at bit 12, `relay` at bit 13, **2 unused bits** (bits 14 to 15).
42. **Bytes 6 to 9:** `sport`, `dport`. **Bytes 10 to 11: unused (padding), 16 bits.**
43. **Bytes 12 to 15:** `seq`. **Bytes 16 to 19:** `transm_r` (media rate in B/s). **Bytes 20 to 35:** `flowname`.
44. **Unused total in the fixed header:** about 32 bits (1 + 8 + 5 + 2 + 16). They are zeroed on send and ignored on receive [CODE]. They survive relay conversion because the relay edits the fixed header in place (item 51).
    - `version` is written (`K/output.c:89`) but never checked on receive [CODE: no read]. `pull` is never used. `relay` is set only by relays.
    - Little-endian only: the layout is whatever the compiler produces [INF for big-endian hosts; no test].

**Per connection-setup packet, with the variable part:**

45. **REQUEST (type 0):** fixed header only, variable length 0 (`U:303-348`). The client sets `version`, `type`, `hdrlen` = 36, `server_rtt` = its `rx_rtt`, ports, `seq` = ISS, `transm_r` = its media rate, `flowname`. The listener reads only ports, `seq`, `flowname` (`H/ipv4.c:1079-1110`; `K/minisocks.c:228-237`). It also reads 16 bytes past the fixed header as `relay_id` even for a bare REQUEST (`ipv4.c:1041, 1110`) [CODE; not verified whether that over-reads].
46. **REGISTER (type 3):** fixed header plus `relay_id[16]` (52 bytes total). Built by a relay from a REQUEST (`gmtp-inter/build.c:509-540`) or by a self-promoting client (`H/ipv4.c:1377-1405`).
47. **REGISTER_REPLY (type 4):** fixed header plus 2 bytes: `ucc_type:2` (**6 spare bits**), `nrelays`, then a list of 20-byte relay entries (up to 69) (`U:160-173`). Fixed-header `transm_r` carries the server's media rate, and `server_rtt` its average RTT (`K/output.c:261-266`). The client reads `server_rtt` and ignores `ucc_type` and `transm_r`.
48. **ROUTE_NOTIFY (type 5):** same layout (`ucc_type:2`, `nrelays`, list). Sent by the client after the reply (`K/input.c:329-333`) and by relays.
49. **REQUESTNOTIFY (type 1):** 36 bytes of variable part (not packed): `rn_code:2` (**6 spare bits** plus 3 bytes of padding), `mcst_addr` at offset 4, `mcst_port` at 8, `relay_id[16]` at 10, `reporter_addr` at 28, `reporter_port` at 32, `max_nclients` at 34 [RUN offsets; `U:190-216`]. Built only by relays (`gmtp-inter/build.c:79-110`).
50. **Sizes [RUN]:** `gmtp_hdr` 36, data 4, ack 4, dataack 8, feedback 8, reset 4, register 16, relay entry 20, register_reply 2, route 2, reqnotify 36, elect_request 17, elect_response 1, delegate 24.

---

## Part D. Cross-cutting facts that decide where a negotiated parameter can live

51. **Fixed-header spare bits survive relays; variable extensions do not.** A relay turns a REQUEST into a REGISTER in place: it changes `type` and `hdrlen` and appends a 16-byte `relay_id` at the tail (`gmtp-inter/build.c:509-540`). A self-promoting client trims everything after the fixed header and rebuilds the REGISTER (`H/ipv4.c:1391-1403`). A REQUEST carrying extra bytes would therefore have them read as the `relay_id` by the listener [INF from CODE]. Put request-time flags in the 32 spare fixed-header bits.
52. **REGISTER_REPLY is the natural echo, but relays regenerate it from stored state.** The relay builds the downstream reply from its flow entry (`input-inter.c:161, 292`; `build.c:222`). New negotiated fields must be added to the relay entry and its builder, otherwise a relay in the path silently drops them.
53. **Old peers ignore unknown bits, so absence of an echo means "not supported".** `check_packet` only requires `hdrlen >= min_len` and `<= skb->len` (`K/input.c:781-786`). Applications must treat a missing echo as a fallback trigger (for example, use UDP/KCP).
54. **Fail-closed signals today:** an unknown packet type (>= 21, 5-bit field allows up to 31) is dropped (`input.c:775`). `version` is not checked, and a longer DATA header is silently stripped (`input.c:31-35`), so neither can gate a negotiated feature.
55. **Per-connection state has a home:** `gmtp_request_sock` (holds `tx_ucc_type` and `flowname` today) and the child creation path (`K/minisocks.c:63-100`), which copies only flowname and sequence numbers. New negotiated fields need a line in each.
56. **Two code trees.** `ipv4.c`, `proto.c` and `gmtp.h` are separate under `H/` and `gmtp/ns3/net/gmtp/`; PR #55 had to edit both copies of `ipv4.c` (+19 each). The uapi header lives in `linux/patches/host-linux-net-next-latest/`.
57. **No integrity or auth on negotiation.** There is no checksum field (the receive path computes `skb->csum` and never compares it, `K/input.c:810`), no authentication, and a REQUEST is accepted from any source until the queue is full (`ipv4.c:1060-1073`) [CODE]. Negotiated fields are spoofable; not a regression, but worth knowing before trusting them.
58. **PR #55 touch points a negotiation change would collide with:** `input.c` (+174: client record ownership, deferred multicast join, `gmtp_sock_connect` GFP_ATOMIC), `output.c` (`gmtp_connect` client table call, `packet_sent` counters), `hash/hash_client.c` (+102), `gmtp-inter/input-inter.c` and `output-inter.c` (stale CLOSED entry, forget_client), `gmtp-inter.c` (ELECT_RESPONSE special case), `ipv4.c` (sock_hold in receive). Sequence any negotiation work after #55 merges to avoid rebasing the connect and request paths.

---

## Part E. Summary: exists, effort, risk

Thesis, Relays, Kernel and PR#55 are risk levels (L low, M medium, H high).

| # | Item | Exists today | Per-socket negotiated in request | Effort | Thesis | Relays | Kernel | PR#55 |
|---|---|---|---|---|---|---|---|---|
| 1-7 | UCC type | Sockopt set-only; reply field; relay-consumed | Not today; request field plus echo plus client read | S to M | L | M | L | M |
| 8 | Upstream data | Mechanically yes, untested; relay misroute risk | Bidirectional bit plus relay bypass | S verify, M flag | M | H | L | L |
| 9 | In-kernel fan-out | Table exists; send loop dead and broken | Local sockopt only, no wire field | M | L | L | M | M |
| 10 | Multicast group | Relay-assigned; no app control or read | Learn: local sockopt (S). Choose: new field (L) | S / L | H | H | M | M |
| 11 | >1400 payload | No; EMSGSIZE above MSS | Frag bit plus new packet type or sub-header | L (adapter S) | M | H | H | L |
| 12 | Reliability and order | None; seq and ACK pieces exist | Mode field plus window and feedback | M ordered, L reliable | H | H | H | M |
| 13 | Multiple channels | No; use one socket per flowname | Channel id in spare byte plus per-channel queues | L | H | M | H | L |
| 14 | Timeout and keepalive | Fixed constants; server check is a stub | Local knobs (S); negotiated interval (M) | S / M | L | L | L | L |
| 15 | Flowname | 16 raw bytes, compare only; MD5 helper unused | Accept-any, derived default, server-assigned | S / M | L | M | L | H for re-key |
| 16 | Userspace (U1/U3) | None in repo | Same fields, in a new code base | L / S | M | H | L | none |
| 16 | Userspace (U2 libos) | Only in DCE sim | n/a | XL | n/a | n/a | n/a | n/a |

---

## Part F. Recommended order for MedXVR

59. **Now, no protocol change:** the adapter fragments to 1400, sends per accepted socket (the supported fan-out), keeps upstream and reliable control on the framework's other channel, and applies its own connect and silence timeouts. Use a distinct flowname per session and per master epoch.
60. **First small kernel changes (S each, after PR #55):** `getsockopt` for `UCC_TYPE`; range check on `UCC_TYPE`; listener accept-any flowname; `GET_CHANNEL`; per-socket `SYN_RETRIES`/`ACK_TIMEOUT` sockopts; server-side dead-peer timer.
61. **Then the negotiation scaffold (M):** one capability word in the REQUEST spare bits, stored in the request sock and copied to the child, echoed in REGISTER_REPLY, and carried by the relay entry. Use it for UCC type first, then fan-out, bidirectional and keepalive.
62. **Defer (L):** reliability, channels, protocol-level fragmentation, publisher-chosen multicast group, any userspace port.

---

## Part G. Read versus inferred, and what I did not check

63. **Read from code:** every `file:line` cite above.
64. **Compiled or observed:** header sizes, field offsets and byte layout (x86_64 GCC), and the DCE logs' `MSS: 1444` and multicast join lines (earlier answers file).
65. **Inferred, not shown by code or a run:**
    - The accepted socket's UCC type coming from `sk_clone` rather than the request sock.
    - Relay misrouting of upstream DATA.
    - Fan-out feasibility details (locking, lifetime).
    - The 5-minute connect timeout (computed).
    - Android raw-socket and NAT behaviour, and all effort figures.
    - The GPL point for libos.
    - Whether the REQUEST `relay_id` read at `ipv4.c:1110` over-reads.
66. **Not checked:** behaviour on a real GMTP kernel (nothing was booted); big-endian layout; how a relay handles an unknown packet type (`gmtp-inter.c:206-225` default branch); the thesis diagram versus code beyond the fixed header.
