<!--
Archived research note. Imported on 2027-01-02 from the former
/workspace/gmtp-cto working folder (snapshot archived at
s3://bot-gmtp-957069781364/workspace/archive/gmtp-cto-2027-01-02/).
-->

> **Archive note (imported 2027-01-02).** This is a research note written on 23 November 2026 (revision 2 the same day) by the former GMTP-CTO bot, recovered from the old `/workspace/gmtp-cto` folder. It describes the code as of `leandromsales/gmtp` `origin/main` `3502f7d39` (22 November 2026); `net/gmtp` there was identical to v0.3.0 `c4631dcec`. It is kept as a snapshot for issue [#179](https://github.com/leandromsales/gmtp/issues/179) and for Paper B. It was not updated to the current `main`, so later changes (for example the CCID work) are not reflected here. The text below is the original note, unchanged.

# GMTP congestion control: what the kernel really does, pluggable CC, and a CUBIC-like UCC

> Revision 2 (23 Nov 2026, 12:30 BRT): section G was added (TCP and DCCP extensible-CC models mapped onto GMTP). G refines Options 1-3 (items 29-31) and the recommendation (items 38-40), and changes or adds decisions 85-92. Items 1-53 are unchanged.

Read-only memo for GMTP-CTO, 23 Nov 2026. Nothing was posted or pushed, and AWS was not touched.

Code: leandromsales/gmtp origin/main 3502f7d39. net/gmtp is identical to v0.3.0 c4631dcec (`git diff c4631dcec origin/main -- gmtp/*/net` is empty). Paths are relative to `gmtp/`. `host/net/gmtp/*` are symlinks to `common/net/gmtp/*`, except gmtp.h, ipv4.c and proto.c. "uapi" means `linux/patches/host-linux-net-next-latest/include/uapi/linux/gmtp.h`. "Thesis" means `thesis/pt-br/mudccp.tex`. "Wendell" means `docs/master-wendell/dissertacao/tex/` in the gmtp repo. [INF] marks an inference that is not yet verified by a run.

## A. Findings (Q1): what the kernel really implements

### A.1 Map of the control loops
1. Three loops exist in code: (a) the relay UCC rate `gmtp_inter.ucc_rx` (one global value per relay node, RCP-shaped); (b) the TFRC receiver on reporters and client-relays; (c) the relay MCC aggregator. Only the server's token-bucket pacer actually throttles packets, and it is driven by the rate field in ACK/FEEDBACK.
2. Wire carriers: the fixed header has one 32-bit `transm_r` (bytes/s) and a 12-bit `server_rtt` (ms), with no spare bits (uapi L76-88). `ucc_type:2` sits in REGISTER_REPLY and ROUTE_NOTIFY (uapi L167-170, L182-185). FEEDBACK adds `orig_tstamp` and `nclients` (uapi L123-126). Only 2 UCC types exist: `GMTP_DELAY_UCC=0`, `GMTP_MEDIA_ADAPT_UCC=1` (uapi L350-355).

### A.2 GMTP-UCC (relay, `common/net/gmtp/gmtp-inter/ucc.c`, `ucc.h`)
3. Constants: alpha=0.3, beta=0.6, gamma=1, theta=0.02 (`ucc.h:11-15`; theta macros are unused). C = `CAPACITY_DEFAULT` = 125,000,000 B/s, which is 1 Gbit/s (the comment says "10 Mbps", which is wrong) (`gmtp-inter.h:24`). The initial `ucc_rx` is 10% of C, so 12.5 MB/s = 100 Mbit/s (the comment says 5%) (`gmtp-inter.c:417-418`). `h_user` = INT_MAX (`gmtp-inter.c:436`). `rx_rate_wnd` = 100 packets (`gmtp-inter.c:424`).
4. Equation `gmtp_ucc_equation()` (`ucc.c:91-186`). It computes y = ucc_bytes*1000/elapsed_ms (L104-108), q = buffer_len*1000 (L98), h = `worst_rtt` (fallback 64 ms) (L112-116), H = min(h, h_user) (L117), and up = round(H/h)*(alpha(C-y) - beta*q/h) (L119-121). **`delta = 0;` is hardcoded (L126)**, so r = clamp(r_prev, 1000, C) (L135-138), and `ucc_rx` stays at 100 Mbit/s forever (#47). The comment says "via RCP" (L86), but nothing adapts.
5. Who runs it: a global timer every `GMTP_DEFAULT_RTT` = 64 ms (`ucc.c:20-29`, armed in `gmtp-inter.c:440-441`), and also every per-flow `ack_timer` (`ucc.c:55`). Each call resets `ucc_bytes` (L141), so y is noisy and the call rate grows with N flows (#47 defect a). This is moot while delta=0.
6. RTT input: `worst_rtt` = max of `gh->server_rtt` over data packets, reset to 1 ms every 100 data packets (`input-inter.c:644-658`). It also takes the REGISTER_REPLY RTT (`input-inter.c:421-422`). It is a windowed max of the *server-reported* RTT, not the thesis's theta=0.02 EWMA of the per-hop RTT_s.
7. Feedback path, relay to upstream. The per-flow `ack_timer` (first armed at 2*64 ms, `input-inter.c:439-440`, then re-armed every `worst_rtt` ms, `ucc.c:61`) builds a GMTP-ACK to the server with `transm_r = min(ucc_rx, entry->rcv_tx_rate)` (`build.c:637`). The same min goes into REGISTER (`build.c:572`). The MCC term is commented out (`build.c:638`). `rcv_tx_rate` starts as the server's `transm_r` from REGISTER_REPLY (`input-inter.c:405-406`) and is overwritten by every ACK from a downstream relay (`input-inter.c:479-482`). So the backward min-propagation over hops exists, but because ucc_rx is constant it carries min(100 Mbit/s, downstream advertisement).
8. Downstream advertisement: when a REGISTER_REPLY is forwarded, the relay clamps `gh->transm_r` to `ucc_rx` (`input-inter.c:427-428`). Data packets are **not** stamped: the server writes `transm_r = tx_media_rate` into every data packet (`output.c:99`), and the relay-side update is commented out with a FIXME (`input-inter.c:637-639`).
9. Server reaction (`common/net/gmtp/input.c:491-521`). On ACK or FEEDBACK it takes an RTT sample, floors `new_tx` at `tx_media_rate/4` (L507-513), and sets `tx_ucc_rate = min(tx_max_rate, new_tx)` (L520). The pacer is a token bucket in jiffies at `min(tx_max_rate, tx_ucc_rate)`, capped at 2 ticks or 2 packets (`output.c:855-894`). It applies **only when `tx_ucc_type == GMTP_DELAY_UCC`** (L864-866). With MEDIA_ADAPT the server is unpaced. At HZ=250 (DCE) the granularity is 4 ms.
10. Relay to relay pacing (`ucc.c:226-293`, `gmtp_inter_delay_cc`). For each downstream relay in `GMTP_OPEN`, `gmtp_inter_data_out()` makes an `skb_copy` and calls `entry->ucc.congestion_control()` (`output-inter.c:160-189`). The rate is `relay->tx_rate` (the downstream relay's last ACK, initially UINT_MAX = unpaced, `relay.c:17`). Defects:
   - (a) `elapsed = jiffies - entry->last_data_tstamp` (L244) subtracts the server's ms timestamp from local jiffies [INF: meaningless value; pacing mostly sends at once].
   - (b) It kmallocs a timer per deferred packet and calls `schedule_timeout(delay2)` from the netfilter hook (L270-285) [INF: sleeping in softirq context, "scheduling while atomic"].
   - (c) `gmtp_inter_build_and_send_pkt()` builds a *new* skb (`build.c:395-478`) and the `skb_copy` from `output-inter.c:172` is never freed in either the delay or media-adapt path [INF: one skb leak per packet per downstream relay; check with kmemleak].
   - (d) The media-adapt drop path (`ucc.c:349-352`) neither frees nor dequeues.
11. MEDIA_ADAPT UCC (`ucc.c:295-353`, server copy `host/net/gmtp/proto.c:1079-1125`) truncates payload to 80/40/20% of its size, or drops, when tx_rate < rx_rate. The only server caller is the relay fan-out loop in `gmtp_sendmsg()` (`proto.c:1146-1170`), which is dead because the lookup that would set `s` is commented out (`proto.c:1138-1140`). So server-side media adaptation never runs.
12. Selection today: the server app sets `GMTP_SOCKOPT_UCC_TYPE` (`sockopt.c:75-81`). Only val>0 is accepted, so you cannot set 0 explicitly, and there is no upper bound. The value is copied to the request sock (`ipv4.c:1104`) and to REGISTER_REPLY (`output.c:266, 302`). The relay binds the function pointer per flow entry (`input-inter.c:408-409`, `ucc.c:189-205`). For type >= 2, `build_ucc` returns 1 and leaves `congestion_control` NULL (entry is kzalloc'd, `hash-inter.c:149`) [INF: NULL call at `output-inter.c:184`]. Wendell's sockopt appendix says UCC_TYPE is "currently not used" (`postextual.tex:180`).

### A.3 GMTP-MCC
13. Receiver side: the Linux DCCP/TFRC receiver library, ported (copyright headers in `mcc/mcc_proto.h`, `mcc/mcc_equation.c`). The pieces are packet history, loss intervals, `mcc_calc_x()` (RFC 3448 equation, b=1, t_RTO=4R, lookup table; `mcc_equation.c:620-666`), and `mcc_rx_packet_recv()` (`mcc/mcc_input.c:179-269`). It runs on sockets with role REPORTER or CLIENT_RELAY (`input.c:583-584`, `input.c:329-340`). Feedback is sent once per RTT (L257-261) or when p rises (L246-252).
14. What feedback carries (`mcc_input.c:46-125`, `output.c:121-127`). `transm_r = rx_max_rate = X_calc`, plus `nclients`. If p=0, `rx_max_rate = ~0U` ("unlimited") (L113-119). X_recv is computed (L72-81) but never sent. There is no sender-side TFRC: no X = min(X_calc, 2·X_recv), no slow start, no no-feedback timer. Reporters send FEEDBACK to the relay; CLIENT_RELAY sockets send ACK straight to the server (`output.c:685-688`). That is Wendell's "MCC adapted for unicast" for self-promoted clients (Wendell `implementacao.tex:606-611`).
15. Relay aggregation (`gmtp-inter/mcc-inter.c`). `gmtp_inter_feedback_rcv()` sums the reporters' rates (`input-inter.c:561-565`). `mcc_timer_callback()` sets `required_tx` = mean, halves it with no feedback, floors it at transm_r/8, and re-arms at 4·RTT (`mcc-inter.c:56-115`, `mcc-inter.h:17-26`). `gmtp_inter_mcc_delay()` busy-waits in the hook (`mcc-inter.c:13-37`, `gmtp-inter.h:190-197`).
16. **The relay MCC timer is never armed.** `timer_setup()` exists (`hash-inter.c:116`), but the only first `mod_timer` is commented out (`input-inter.c:689-690`); the callback re-arms only itself (`mcc-inter.c:112`). It was active in the 4.1 and 4.9.50 trees (`linux/host/old/linux-4.9.50/.../input-inter.c:663`) and commented out in the 5.4.21 port (`linux/host/old/linux-5.4.21/.../input-inter.c:673-674`). So `required_tx` stays 0 (`hash-inter.c:100`), and `gmtp_inter_mcc_delay()` returns at once (`mcc-inter.c:22-23`). Reporter feedback is summed and never used, and it is not propagated upstream (`build.c:638` is commented out). **In v0.3.0 the multicast leg is open-loop too.** This contradicts #47's statement that "all congestion response in the current results comes from GMTP-MCC".
17. With relays, the only active rate signal to the server is min(100 Mbit/s, the downstream relay's advertisement), floored at media/4. The one place a TFRC rate reaches a server is a CLIENT_RELAY (self-promoted client) socket [INF]. So in the A1/A2/B1 relay cells GMTP ran at the media rate (A1: 300 kB/s on 100 Mbit/s), with no CC acting.

### A.4 Divergences from thesis and dissertation (code vs text)
18. UCC update R(t) = R(t-H)[1 + (H/h0)(...)/(gamma·C)] (thesis 1683-1686, 1781): it is disabled (delta=0, a 2016 compile workaround per #47), so UCC is a static 0.1·C cap. Also H/h0 is an integer division, the 64-bit divide is missing, and C is a constant (#47 a-e).
19. h0 should be an EWMA with theta=0.02 of the per-hop RTT_s (thesis 1690-1694). The code uses a windowed max of the server's RTT (item 6). Relays forward copies whose header still carries the server's `server_rtt` [INF: downstream relays never see a per-hop RTT]. The server's own EWMA is inverted: `rtt_ewma(avg,new,w) = (w·avg + (1000-w)·new)/1000` (`gmtp.h:92-95`) with `GMTP_RTT_WEIGHT=20` "0.02" (`gmtp.h:85`) gives the new sample weight 0.98.
20. The thesis has R_p stamped hop by hop in *data* packets on the way down (thesis 179, 1767-1774). In the code it only rides REGISTER_REPLY downstream and ACK upstream (items 7-8).
21. Thesis initial RTT_s = 1 s in Register-Reply (thesis 1764). The code sends the server's `tx_avg_rtt` (`output.c:94-95`) and defaults to 64 ms.
22. MCC RTT EWMA with theta=0.25 (thesis 2145): the code uses weight 900, so the new sample weighs 0.1 (`mcc_input.c:92, 244`).
23. MCC relay rate = mean of the reporters' rates each RTT (thesis 2147): dead (item 16). The interval is 4·RTT, not RTT. Wendell's 12-RTT reporter timeout (`implementacao.tex:498-499`) is commented out (`mcc-inter.c:98-102`).
24. Wendell calls MCC a TFMCC adaptation (`fundamentacao.tex:192`). The code has no TFMCC mechanisms (suppression rate, CLR, RTT max field). It is TFRC with elected reporters, as the thesis says.
25. Unit and arithmetic issues [INF]: `mcc_first_li()` uses `rx_rtt` in ms where TFRC expects µs (`mcc_input.c:145-148, 168`), so the implied first-interval p is off by ~10^3. Payload length is `hdrlen*4` in one branch and `hdrlen` in the other (`mcc_input.c:190-191` vs `208`). `gmtp_inter_mcc_delay()` mixes jiffies and ms (`mcc-inter.c:18-28`). `sum_feedbacks` is a u32 sum of possible `~0U` values (`hash-inter.h:93`).
26. MEDIA_ADAPT UCC (payload trimming) is not in the thesis UCC section I read (1652-1904). Wendell only says the server tells relays whether to adapt (`implementacao.tex:176`).

## B. Options (Q2): pluggable UCC and MCC with per-app choice and renegotiation

27. A structural point that drives the design: a unicast leg (server→relay or relay→relay) carries **one flow shared by every client behind it**, and the multicast leg is shared by the whole LAN group. A per-client CC choice is therefore not meaningful on either leg. The decision belongs to the flow owner (server app), or to the relay as hop-local policy. Clients can only send hints (e.g. a latency target) [design inference].
28. Wire constraints: the fixed header has no spare bits. `ucc_type:2` is in a byte with 6 unused bits (REGISTER_REPLY, ROUTE_NOTIFY; `rn_code:2` in REQUESTNOTIFY likewise). Variable-part sizes are fixed per type (`gmtp_packet_hdr_variable_len`, uapi L303-348), so adding feedback fields (X_recv, p, loss count, delivery rate) means a wire change and a `GMTP_VERSION` bump, or an options/TLV area that does not exist today.
29. **Option 1, minimal (about 1.5-2 weeks).** Internal ops table only.
   - Turn `gmtp_inter_ucc_protocol` into `gmtp_cc_ops {init, on_ack/feedback, on_timer, rate, release}` for the relay and the server.
   - Widen `ucc_type` to 4 bits inside the existing byte (16 ids).
   - The server chooses at open (existing sockopt, fix the 0/upper-bound check), and the relay instantiates per (flow, downstream relay).
   - No mid-connection change.
   - Pros: tiny wire risk, and it reproduces the current results as `static`.
   - Cons: no negotiation or switching, and no new feedback fields, so only controllers that fit `transm_r` plus RTT.
30. **Option 2, recommended (about 4-6 weeks).** A registry plus server-driven switching. Everything in Option 1, plus:
   - (a) `gmtp_register_cc()` on an RCU list with `GMTP_SOCKOPT_CC_NAME` and sysctl `net.gmtp.cc_default`, as in #47 §2.
   - (b) A 1-byte CC id and a 1-byte epoch in REGISTER_REPLY/ROUTE_NOTIFY (wire bump).
   - (c) A new FEEDBACK/ACK v2 carrying {X_recv, loss events, RTT sample, delivered bytes}.
   - (d) Mid-connection switch initiated only by the server: it re-sends REGISTER_REPLY with id and epoch+1 down the tree, and each relay swaps ops at the next control interval, seeding the new controller with the current rate and RTT (like a `TCP_CONGESTION` change on a live socket).
   - (e) Different hops may run different controllers, which is legal because the legs are segmented.
   - Relay cost: per-(flow, downstream) controller state and timers (today there is one global `ucc_rx`), plus one hrtimer pacer per downstream (#47 §2.5).
   - Pros: real experiments with several algorithms, and safe switching.
   - Cons: wire break, and more relay state and memory per flow.
31. **Option 3, full negotiation (about 3-4 months).**
   - Clients and relays advertise capability lists in REQUEST/REGISTER.
   - The server picks from the intersection along the path.
   - Clients can request a renegotiation (a CC-UPDATE packet), and relays arbitrate when several flows share an egress (Congestion-Manager-style aggregate, RFC 3124) so per-flow algorithms do not fight inside one relay.
   - Pros: matches Leandro's "app chooses and renegotiates".
   - Cons: new packet types, a state machine at each relay, conflict resolution when downstream branches disagree, a large test matrix, and a weak benefit given item 27.
32. MCC pluggability is easier than UCC because the rate is computed at the reporter (receiver-based). The algorithm id can ride REQUESTNOTIFY (spare bits) to reporters. The relay aggregation rule (mean, min or percentile, #47 open question 2) is a relay-side op.

## C. Options (Q3): replacing UCC with a CUBIC-like controller

33. What the current UCC does under competition, from the code:
   - It is open-loop. The rate is min(media, 100 Mbit/s), with a server floor of media/4 even if a controller asked for less (items 9, 17).
   - Against TCP CUBIC/BBR, when media is below the fair share GMTP keeps its rate and only feels the competitor's queueing delay and loss (A1 pilot: GMTP 300 kB/s vs 1 CUBIC on 100 Mbit/s, so nothing binds). When media is above the fair share GMTP does not back off, and TCP yields. GMTP is then unfair *to* TCP, and its own losses go unrecovered (no retransmission) [INF].
   - Against unresponsive UDP, GMTP and UDP share drop-tail loss in proportion to their rates. Neither yields [INF].
   - So the risk today is unresponsiveness, not being out-competed. Leandro's "GMTP-UCC will suffer" applies once UCC becomes responsive.
34. The legs lack the signals any loss-based CC needs.
   - Relays do not detect loss on the incoming unicast stream: the sequence check is commented out (`input-inter.c:704-708`) and `gmtp_update_stats()` counts bytes only.
   - ACKs are per-RTT summaries, not per-packet. A CUBIC-like UCC therefore needs the downstream relay to measure loss events and RTT per leg and report them (Option 2 item c). The TFRC receiver library already in the tree (item 13) can be reused at the downstream relay for that.
35. Rate-based vs window-based.
   - GMTP is DCCP-like and paced, with per-RTT feedback and no per-packet ACK clock. A rate-based form is the natural fit: R(t) = W_cubic(t)·s/sRTT, with W_cubic(t) = C(t-K)^3 + W_max, beta=0.7, K = cbrt(W_max(1-beta)/C), C=0.4, plus the Reno-friendly region (RFC 9438 §4.3), the app-limited freeze (RFC 9438 §5.8 / RFC 7661) and fast convergence.
   - A window-based variant (QUIC-style cwnd plus pacing = cwnd/sRTT) would need CCID2-like ack vectors (RFC 4341), which means more feedback overhead.
36. Literature-backed alternatives:
   - (a) **TFRC (RFC 5348, obsoletes 3448), DCCP CCID3 (RFC 4342).** Smooth and equation-based, and it is "TCP-friendly" in the Reno sense. CUBIC's response function grows faster than Reno's at high BDP (RFC 9438 §5.2), so TFRC flows can get less than a CUBIC competitor there. Known TFRC limitations are slow response and under-utilisation (Rhee & Xu, SIGCOMM 2005). This partly supports Leandro's concern for the MCC path.
   - (b) **CUBIC (RFC 9438, obsoletes 8312).** It is the de facto Internet default, so CUBIC-friendliness is the realistic fairness target. It is loss-based, fills buffers (adding delay for live media), and needs the loss and RTT signals of item 34.
   - (c) **BBRv1/v2/v3 (Cardwell et al., ACM Queue 2016; draft-ietf-ccwg-bbr for v3).** Model-based (delivery rate, min RTT) and low-queue. v1 is unfair with CUBIC depending on buffer depth (Hock et al. 2017; Ware et al. IMC 2019); v2/v3 add loss/ECN bounds. This is #47 P4.
   - (d) **DCCP CCID2 (RFC 4341).** TCP-like AIMD window with ack vectors.
   - (e) **RMCAT media CC (NADA RFC 8698, SCReAM RFC 8298).** Rate-based and designed for interactive media, with delay signals [worth a literature look; not evaluated here].
   - (f) **Against unresponsive UDP no end-host CC helps.** The remedies are in the network: FQ/AQM (fq_codel RFC 8290, RFC 7567), circuit breakers (RFC 8084) and RFC 8085 guidance. GMTP relays sit in routers (netfilter), so a relay could apply per-flow fair queueing on its own egress [design inference].
37. Platform notes:
   - Linux removed DCCP in 6.16 (net-next-6.16 pull, "Retire DCCP socket", May 2025), so CCID2/3 can't be linked from net-next 7.3. GMTP must carry its own code, as it already does with `mcc/`.
   - The box's DCE kernel config has `CONFIG_TCP_CONG_CUBIC=y` but `# CONFIG_TCP_CONG_BBR is not set` (`/workspace/workspace-cursor-phd-thesis/gmtp/linux/ns3/linux-net-next-nuse-latest/.config:913,927`). A BBR competitor needs a libsim rebuild, and 5.10 has BBRv1 only.

## D. Recommendation

38. Do not replace UCC with CUBIC as the first step. First make the existing loops real and observable (v0.5.0 phase 0, about 1-2 weeks):
   - Fix the relay MCC timer and its propagation upstream.
   - Fix the skb leak, the `schedule_timeout`/busy-wait in hooks and the unit bugs (items 10, 15, 19, 25).
   - Add per-leg seq-gap loss and RTT measurement at the downstream relay.
   - Add tracepoints for every rate decision.
   - Keep delta=0 as the `static` baseline (#47 P0) so v0.3.0 results stay reproducible.
39. Then use Option 2 (item 30) with four leg controllers: `static`, `rcp` (#47 P1), `tfrc-leg` (RFC 5348, reusing `mcc/` at the downstream relay; the TCP-friendly media baseline) and `cubic-rate` (item 35; the CUBIC-competitive variant). Leave `bbr-like` (#47 P4) for after this comparison. Couple every responsive controller with media adaptation (a bitrate ladder, not today's payload trimming), because CUBIC's beta=0.7 cuts will otherwise become server-side queueing or drops [INF].
40. Treat UDP fairness as a policy decision, not a CC feature. Document the existing media/4 floor (`input.c:507-513`) as the semi-responsive minimum, and test relay-side FQ separately.

## E. Minimal experiment plan (box only, NS-3/DCE, no AWS)

41. E0 (sanity): build with the phase-0 fixes, plus a user-space fixed-point replay of the rate code (#47 P1 eval 1). Check kmemleak/RSS per trial against v0.3.0 (pilot RSS ~200 MB/trial; box has 8 cores, 15 GB, so 3-4 trials in parallel).
42. E1 (show the problem, v0.3.0 vs phase 0): `dce-gmtp-a1` dumbbell.
   - Setup: bottleneck 10 Mbit/s (not 100, so the media rate matters), RTT 20 and 100 ms, drop-tail queue 1×BDP and 4×BDP, media 2/6/12 Mbit/s, 1 and 4 CUBIC cross flows (`tcp-bulk.cc`, `--cc cubic`).
   - Metrics: GMTP goodput, loss, p95 delay; TCP throughput; Jain over bottleneck flows; time series of `tx_ucc_rate`, `ucc_rx` and `required_tx`.
   - Expected: GMTP holds its media rate whatever the competition (item 33).
43. E2 (UDP): the same dumbbell with a UDP CBR competitor at 50/90/120% of the bottleneck instead of CUBIC (`udp-mcst-*` apps or a simple DCE UDP sender). Optional: the ns-3 FqCoDel queue disc on the bottleneck as a network-side control.
44. E3 (BBR): rebuild libsim with `CONFIG_TCP_CONG_BBR=y` and repeat the E1 key cells with `--cc bbr`.
45. E4 (validate): rerun E1-E3 with `tfrc-leg` and `cubic-rate`, plus a 2-relay chain (`dce-gmtp-relay`) to exercise relay-to-relay legs.
   - Accept if all of these hold: Jain >= 0.9 against N CUBIC when media >= the fair share; no starvation of either side; convergence to within 10% of the fair share within about 10 RTTs; rate CoV is reported; media loss below the v0.3.0 baseline.
46. Size: 3 media × 2 RTT × 2 buffers × 3 competitor kinds = 36 cells. Run 1 seed first (about 36 trials × ~10-15 min wall, under a day on the box), then 5 seeds on the 8-10 decisive cells. Cost USD 0, box only.

## F. Open decisions for Leandro

47. Was the relay MCC timer deliberately disabled in the 5.4.21 port? Should the article-1 text say that v0.3.0 ran with both UCC and relay MCC open-loop (items 16-17)? This affects how #47 and the paper describe the results.
48. Who chooses the algorithm: the server per flow (recommended, item 27), the relay per hop, or full client negotiation (Option 3)?
49. Is mid-connection switching required in v0.5.0, or only selection at open?
50. Is a wire break with a `GMTP_VERSION` bump acceptable (CC id plus richer feedback)?
51. What is the fairness target: Reno-friendly (TFRC), CUBIC-friendly, or both reported?
52. How should GMTP behave against unresponsive UDP: keep a minimum-rate floor (media/4 today), back off fully, or rely on relay FQ?
53. Should `rcp` (P1) be restored for the comparison, or only `static` plus the new variants (#47 question 2)?

## G. Revision 2: the Linux TCP and DCCP extensible-CC layers as models

Reference tree: `linux/host/old/linux-5.4.21/` in the gmtp repo (it still has `net/dccp`; mainline removed DCCP in 6.16). Paths in this section are relative to that tree unless they start with `gmtp/`.

### G.1 TCP (`tcp_congestion_ops`)
54. **Ops struct** (`include/net/tcp.h:1037-1075`):
   - Required: `ssthresh`, `undo_cwnd`, and either `cong_avoid` or `cong_control`.
   - Optional: `init/release`, `set_state`, `cwnd_event`, `in_ack_event`, `pkts_acked(ack_sample)`, `cong_control(rate_sample)`, `get_info`.
   - Identity: `name[TCP_CA_NAME_MAX=16]` (`:994`), `owner`, a jhash `key`, and `flags` (`TCP_CONG_NON_RESTRICTED`, `TCP_CONG_NEEDS_ECN`, `:1001-1003`).
   - Registration checks the required ops and key uniqueness, then adds to an RCU list (`net/ipv4/tcp_cong.c:70-96`). Unregistration does `synchronize_rcu` (`:104-119`).
55. **Call sites**, so the role of each hook is concrete (`net/ipv4/tcp_input.c`):
   - `ssthresh` on recovery/loss entry: `:2004`, `:2474`.
   - `undo_cwnd` on spurious-loss undo: `:2364`.
   - `pkts_acked` per cumulative ACK with an RTT sample: `:3240-3245`.
   - `cong_control` short-circuits the stack's own cwnd logic, which is how BBR works: `:3323-3331`.
   - `cong_avoid`: `:2984`.
   - `set_state` on CA state transitions: `include/net/tcp.h:1120-1121`.
   - `in_ack_event`: `:3543`.
56. **Per-socket private area:** `icsk_ca_priv[104/8]`, `ICSK_CA_PRIV_SIZE = 13*8 = 104 B` (`include/net/inet_connection_sock.h:138-139`). Each algorithm checks its size with `BUILD_BUG_ON` (e.g. `net/ipv4/tcp_cubic.c:472`, `tcp_bbr.c:1157`). The area is fixed-size and inline, with no allocation.
57. **Selection and policy:**
   - The default comes from sysctl `net.ipv4.tcp_congestion_control` (`net/ipv4/sysctl_net_ipv4.c:878-882`), set via `tcp_set_default_congestion_control` (`tcp_cong.c:215-238`). It is per netns, and the default is marked non-restricted.
   - `tcp_available_congestion_control` and `tcp_allowed_congestion_control` (`sysctl_net_ipv4.c:554-560`) are backed by `tcp_get_available/allowed` and `tcp_set_allowed` (`tcp_cong.c:249-329`).
   - Autoload is `request_module("tcp_%s")`, only with `CAP_NET_ADMIN` (`tcp_cong.c:37-45`).
   - Sockopt `TCP_CONGESTION` takes a name string (`net/ipv4/tcp.c:2802-2820`) and calls `tcp_set_congestion_control(..., load=true, reinit=true, ns_capable(CAP_NET_ADMIN))` (`tcp_cong.c:336-383`). A non-allowed algorithm needs `CAP_NET_ADMIN` (`:373-374`).
58. **Mid-connection switch semantics:** `tcp_reinit_congestion_control()` (`tcp_cong.c:190-202`) calls `release()` on the old algorithm, swaps ops, **zeroes the private area**, and calls `init()` if the socket is not closed.
   - Generic state in `tcp_sock` (cwnd, ssthresh, srtt, pacing) is **kept**. So a switch keeps the current window and loses only the algorithm's private memory. CUBIC restarts its epoch and BBR restarts STARTUP-like probing.
   - Setting the current algorithm again is a no-op (`:353-356`).
   - `icsk_ca_dst_locked` (route-pinned CA) refuses the change (`:343-344`).

### G.2 DCCP (CCIDs)
59. **Ops struct `ccid_operations`** (`net/dccp/ccid.h:45-86`) is split into a **sender half (HC-TX) and a receiver half (HC-RX)**:
   - Each half has its own `obj_size` and kmem slab (`:49-54`).
   - The hooks are `ccid_hc_{rx,tx}_init/exit`, `rx_packet_recv` and `tx_packet_recv` (feedback), `rx/tx_parse_options`, `rx_insert_options`, `tx_send_packet`, `tx_packet_sent`, `get_info` and `getsockopt`.
   - In this tree only the RX half has `insert_options`.
   - The private block is `struct ccid { ops; ccid_priv[0]; }` (`:96-104`), allocated and zeroed per half (`ccid.c:140-160`). It is variable size and per algorithm, unlike TCP's fixed 104 B.
60. **Sending decision API** (`ccid.h:134-169`): `tx_send_packet()` returns one of:
   - `CCID_PACKET_SEND_AT_ONCE`;
   - a delay in ms up to `CCID_PACKET_DELAY_MAX = 0xFFFF`;
   - `CCID_PACKET_WILL_DEQUEUE_LATER` (the CCID drives dequeueing itself);
   - `CCID_PACKET_ERR`.

   `dccp_write_xmit` acts on it and arms `dccps_xmit_timer` (`net/dccp/output.c:311-355`). Accounting is via `tx_packet_sent` (`:285`). Input goes to both halves through `dccp_deliver_input_to_ccids()` (`net/dccp/input.c:170-183`). Options are parsed per half (`net/dccp/options.c:214, 229`) and inserted at `:575`.
61. **Registration is static**, not a TCP-style module registry: a compile-time array `ccids[]` (`ccid.c:16-21`) and `ccid_by_number()` (`:23-31`), with slabs created at init (`:98-115`, `:191-199`). Kconfig offers only CCID2 (always) and `IP_DCCP_CCID3` (`ccids/Kconfig:60-74`). **CCID4 (RFC 5622, TFRC-SP) is not in this tree** [it lived in the out-of-tree DCCP test tree; not verified here].
62. **Sockopts** (`include/uapi/linux/dccp.h:225-232`, `net/dccp/proto.c:480-516, 643-650`):
   - `DCCP_SOCKOPT_CCID` sets a **preference list** for both halves; `TX_CCID` and `RX_CCID` set one half each.
   - `AVAILABLE_CCIDS` reads the built-in list.
   - `CCID_RX_INFO` and `CCID_TX_INFO` (128/192) pass through to the CCID's own getsockopt.
   - The defaults are sysctls `net.dccp.default.tx_ccid` and `rx_ccid` (`net/dccp/sysctl.c:15-32`), moved to the front of the preference list (`feat.c:1481-1489`).
63. **Feature negotiation** (RFC 4340 §6):
   - Change L/R and Confirm L/R options (`uapi dccp.h:158-161`), with a per-feature table that gives location (TX or RX), reconciliation type and default (`net/dccp/feat.c:152-162`).
   - CCID is **SP** (server-priority, default 2).
   - **Server-priority reconciliation:** pick the first entry of the *server's* list that also appears in the client's list (`dccp_feat_preflist_match`, `feat.c:1019-1028`; `dccp_feat_reconcile`, `:1061-1085`), with a fallback to the default on failure (`:1165-1182`).
   - **Dependencies:** choosing a CCID pulls in other features automatically. CCID2 forces Send Ack Vector; CCID3 forces Send Loss Event Rate and NDP Count and disables Ack Vectors (`feat.c:838-930`, `dccp_feat_propagate_ccid :942`, server side `:998-1015`).
   - Activating a value calls a handler. For CCID, `dccp_hdlr_ccid()` creates a **fresh** `ccid_new()` and deletes the old half (`feat.c:36-52`), so no state is carried over.
64. **Mid-connection CCID change:**
   - RFC 4340 lets features be renegotiated after setup.
   - **Linux refuses it.** `dccp_feat_register_sp()` returns `-EISCONN` unless the socket is CLOSED (`feat.c:752-756`). In OPEN/PARTOPEN, only NN features are processed (`dccp_feat_handle_nn_established`, `feat.c:1286-1310`, dispatch `:1422-1427`). The source comment says SP features such as CCID "can have non-predictable outcomes ... and are inter-dependent", so they are excluded (`:1300-1304`).
   - In Linux, a CCID is therefore fixed for the connection's lifetime.
65. **CCID2 (RFC 4341):** TCP-like AIMD window, Ack Vectors mandatory, Ack Ratio (`ccids/ccid2.c`, ops `:772-782`). Window-based, with an ACK clock.
66. **CCID3 (RFC 4342):** TFRC. The receiver measures p and X_recv and sends options; the sender computes X and paces with `tx_send_packet` delay codes (ops `ccids/ccid3.c:837-854`). It uses the shared TFRC library `ccids/lib/` (loss_interval, packet_history, tfrc_equation).
67. **CCID4 (RFC 5622):** TFRC-SP for small packets; experimental and not in this tree.

### G.3 What survives of DCCP in GMTP today
68. **The DCCP socket skeleton survives:** `gmtp_sock` embeds `inet_connection_sock` (`linux/patches/host-linux-net-next-latest/include/linux/gmtp.h:178-181`), and the input/output shapes are kept.
   - `gmtp_deliver_input_to_mcc()` is a copy of `dccp_deliver_input_to_ccids()` with the TX half commented out (`gmtp/common/net/gmtp/input.c:402-414` vs `net/dccp/input.c:170-183`).
   - `gmtp_close` still says "delayed by the CCID" (`gmtp/host/net/gmtp/proto.c:707-710`).
69. **Only CCID3's receiver half and the TFRC library survive.** They were *flattened* into `gmtp_sock`: the `rx_*` fields (`include/linux/gmtp.h:154-217`) are the `ccid3_hc_rx_sock` fields (`net/dccp/ccids/ccid3.h:128-139`, including `#define rx_pinv rx_li_hist.i_mean`). `gmtp/common/net/gmtp/mcc/{loss_interval,packet_history,mcc_equation}.c` are ports of `ccids/lib/*`.
70. **None of the extensibility machinery survives:**
   - no `struct ccid` or `ccid_operations` indirection;
   - no CCID3 sender half, so no `tx_send_packet` decisions (GMTP pacing is hand-written in `gmtp_flush_write_queue`);
   - no feature negotiation (no Change/Confirm, no `feat.c`, no option parsing or insertion);
   - no CCID sockopts or sysctls.

   `rg -i 'ccid|feat'` over `gmtp/common/net/gmtp` finds only comments. The only selection left is the 2-bit `ucc_type` (items 2, 12).

### G.4 Mapping onto GMTP
71. **Adopt from DCCP:**
   - (a) The **split TX/RX halves**. In GMTP the halves sit on *different nodes of a leg*: TX at the upstream sender (server socket or relay egress), RX at the downstream receiver (relay ingress or reporter).
   - (b) **Per-algorithm variable private blocks** from a slab. Relays have no `struct sock` per leg, so the state must hang off `gmtp_inter_entry`/`gmtp_relay`, and TCP's fixed inline 104 B does not apply.
   - (c) The **`tx_send_packet` decision codes**, in ns instead of ms, to drive one hrtimer pacer per leg.
   - (d) **Server-priority SP reconciliation** with preference lists.
   - (e) A **dependency table**: an algorithm declares the report type it needs from the RX half (e.g. `cubic-rate` needs loss-event counts and RTT; `tfrc` needs p and X_recv). Negotiation fails over to a default if the peer can't provide it.
72. **Adopt from TCP:**
   - (a) A **dynamic name registry** with RCU, module ownership and refcounts, plus `request_module("gmtp_cc_%s")` gated by `CAP_NET_ADMIN`.
   - (b) **Sysctls** `net.gmtp.ucc_default`, `net.gmtp.mcc_default`, `net.gmtp.cc_available`, `net.gmtp.cc_allowed`.
   - (c) **Reinit semantics:** keep generic leg state (current rate, srtt, min_rtt, loss rate) and reset only the private block. This beats DCCP's fresh `ccid_new()`, which would restart a live stream from scratch.
   - (d) The **`cong_control(rate_sample)` shape** for model-based controllers (BBR-like).
73. **Does not fit:**
   - (a) TCP's ACK-clocked hooks (`cong_avoid`, `ssthresh`, `undo_cwnd`, `pkts_acked`) assume per-packet cumulative ACKs and retransmission. GMTP has neither on its legs, so only report-driven hooks make sense.
   - (b) Per-socket and per-application choice (both models). One leg carries a flow shared by every downstream client, and one multicast leg serves a whole group (item 27). The owner of the choice is the flow's server policy plus the hop-local relay.
   - (c) End-to-end two-party negotiation (DCCP). A GMTP path is a chain of legs and a tree, so negotiation must be **per leg**, with the server's flow policy propagated downstream as a preference list.
   - (d) For multicast there is no per-receiver negotiation. The relay picks one MCC per LAN group that all reporters support, and REQUESTNOTIFY tells clients which RX half to run. Non-reporters run no RX half.
   - (e) DCCP's "no SP change once OPEN" rule. GMTP needs controlled per-leg switching (item 76).
74. **Refined structs (sketch):**
```c
struct gmtp_cc_report {            /* RX half -> TX half, in FEEDBACK/ACK v2 */
	u8  epoch; u8 flags;           /* flags: ECN seen, app-limited, ... */
	u16 nclients;                  /* MCC only */
	u32 rtt_us, x_recv;            /* B/s, 32-bit for now (open decision 4 of #47) */
	u32 p_inv;                     /* 1/p scaled, TFRC */
	u32 delivered, lost_events;    /* since last report */
};
struct gmtp_cc_seed { u64 rate; u32 srtt_us, min_rtt_us, p_inv; };
struct gmtp_cc_leg {               /* one per (flow, downstream relay) or per multicast group */
	const struct gmtp_cc_ops *ops; u8 epoch, pending_id, kind; /* UCC | MCC */
	struct hrtimer pacer; u64 rate; u32 srtt_us, min_rtt_us;   /* generic, kept on switch */
	void *tx_priv, *rx_priv;       /* from ops slabs (DCCP style) */
};
struct gmtp_cc_ops {
	struct list_head list; u8 id; char name[GMTP_CC_NAME_MAX]; struct module *owner;
	u32 flags;                     /* GMTP_CC_UCC | GMTP_CC_MCC | NON_RESTRICTED */
	u32 needs_report;              /* dependency bitmask on gmtp_cc_report fields */
	u16 tx_priv_size, rx_priv_size;
	int  (*tx_init)(struct gmtp_cc_leg *, const struct gmtp_cc_seed *);
	void (*tx_exit)(struct gmtp_cc_leg *);
	long (*tx_send_packet)(struct gmtp_cc_leg *, struct sk_buff *); /* 0 | delay ns | LATER | <0 */
	void (*tx_packet_sent)(struct gmtp_cc_leg *, unsigned int len, u32 seq);
	void (*tx_on_report)(struct gmtp_cc_leg *, const struct gmtp_cc_report *);
	void (*tx_on_timeout)(struct gmtp_cc_leg *);            /* no report for k*RTT */
	u64  (*tx_rate)(struct gmtp_cc_leg *);                  /* advertised upstream / paced */
	int  (*rx_init)(struct gmtp_cc_leg *); void (*rx_exit)(struct gmtp_cc_leg *);
	void (*rx_packet_recv)(struct gmtp_cc_leg *, struct sk_buff *);
	bool (*rx_report_due)(struct gmtp_cc_leg *, struct gmtp_cc_report *);
	int  (*parse_opt)(struct gmtp_cc_leg *, u8 type, const u8 *val, u8 len);
	int  (*insert_opt)(struct gmtp_cc_leg *, struct sk_buff *);
	size_t (*get_info)(struct gmtp_cc_leg *, void *buf, size_t len);
};
int gmtp_register_cc(struct gmtp_cc_ops *); void gmtp_unregister_cc(struct gmtp_cc_ops *);
```
75. **Wire (GMTP_VERSION 2):**
   - Fixed fields: in REGISTER_REPLY and ROUTE_NOTIFY, replace `ucc_type:2` with `u8 ucc_id; u8 mcc_id; u8 cc_epoch`. In REQUESTNOTIFY, add `u8 mcc_id; u8 cc_epoch` for clients and reporters.
   - A new **CC option area**: TLVs `{u8 type; u8 len; val}` after the fixed variable part, using `hdrlen` (today variable lengths are fixed per type, uapi L303-348). Types:
     - `CC_PREF_UCC` and `CC_PREF_MCC`: SP preference list, in REQUEST (client MCC hint), REGISTER (downstream relay's supported UCC list) and REGISTER_REPLY (the server's flow policy list for downstream legs);
     - `CC_CHANGE {leg, id, epoch}`;
     - `CC_CONFIRM {leg, id, epoch}`;
     - `CC_PARAM {id, opaque}`, for algorithm-specific values through `parse_opt` and `insert_opt`.
   - FEEDBACK and ACK v2 carry `gmtp_cc_report`.
76. **Per-leg negotiation and switching:**
   - **Open:** the downstream node lists its supported RX halves in REGISTER. The upstream node, which is the feature location like DCCP's TX CCID, reconciles with *its* list first (server priority). Its list is the server's flow policy, filtered by local `cc_allowed`. It answers with `ucc_id` and epoch 0 in REGISTER_REPLY and forwards the flow policy list for the next leg.
   - **Switch:** the upstream node sends `CC_CHANGE(id, epoch+1)` on the leg. The downstream node instantiates the new RX half, keeps the old one until it sees data stamped with the new epoch, and answers with `CC_CONFIRM` in its next ACK. The upstream node then runs `tx_exit(old)` and `tx_init(new, seed)` with the current rate and RTT (TCP reinit semantics, item 58).
   - **Fallback:** reports carrying an old epoch are dropped. With no confirm within k·RTT, the upstream node keeps the old controller.
   - **Isolation:** other legs are unaffected, since the path is already segmented.
   - **MCC:** the relay switches its group controller and announces `mcc_id` and epoch in a REQUESTNOTIFY to reporters. Their confirms come back in FEEDBACK v2.
   - **Who can trigger:** the server app (`setsockopt` while OPEN → its first leg plus a policy update propagated downstream), a relay admin (sysctl, hop-local), and clients only as an MCC *hint* via `CC_PREF_MCC`.
77. **Sockopts:**
   - `GMTP_SOCKOPT_UCC` and `GMTP_SOCKOPT_MCC` take a name or an id preference list (like `DCCP_SOCKOPT_CCID`). They are allowed while OPEN, and then trigger item 76.
   - `GMTP_SOCKOPT_AVAILABLE_CC` (get).
   - `GMTP_SOCKOPT_CC_TX_INFO` and `CC_RX_INFO` pass through to `get_info`.
   - Keep `GMTP_SOCKOPT_UCC_TYPE` as a deprecated alias (0=`static`, 1=`media-adapt`).

### G.5 Refined options (these replace items 29-31)
78. **Option 1′, minimal (about 2 weeks):**
   - `gmtp_cc_ops` with split TX/RX halves and slab private blocks, but a static built-in table (DCCP-style).
   - Ids carried in the spare bits of today's `ucc_type` byte (16 ids).
   - The server picks at open; no renegotiation and no new report fields.
   - Wrap today's code as `static` (P0) and `media-adapt`, and the reporter TFRC as `tfrc` (RX half).
   - Pros: low risk, wire-compatible. Cons: no new controllers that need richer reports.
79. **Option 2′, recommended (about 5-7 weeks):**
   - Option 1′ plus the TCP-style registry, sysctls and sockopts (items 72, 77).
   - GMTP_VERSION 2 with the CC fields and TLVs (item 75).
   - Per-leg server-priority negotiation with the dependency bitmask (items 71e, 76).
   - FEEDBACK/ACK v2 reports.
   - Epoch-based per-leg switching started by the upstream node or the server; client MCC hints only.
   - Main cost: per-leg state, hrtimer pacers at relays, and the negotiation state in `gmtp_inter_entry`. Purpose-built CC negotiation is a few hundred lines, not a port of DCCP's ~1.5k-line generic `feat.c`.
80. **Option 3′, full (about 3-4 months):**
   - A generic DCCP-like feature-negotiation engine (Change/Confirm L/R for any feature, Mandatory, NN and SP types, dependency propagation as in `feat.c:838-1015`).
   - Client-initiated renegotiation propagated across the relay tree.
   - Relay-egress coordination across flows (Congestion-Manager style).
   - Only worth it if GMTP needs more negotiable features than CC (e.g. checksum coverage, ack ratio, ECN).

### G.6 Refined recommendation (this replaces item 39; items 38 and 40 stand)
81. **Phase 0 stays first** (item 38).
82. **Then Option 2′:**
   - Take the **DCCP shape**: TX/RX halves, a slab private block, send-packet decision codes, server-priority SP lists and dependencies.
   - Take the **TCP lifecycle**: registry, sysctls, autoload under `CAP_NET_ADMIN`, and reinit that keeps the generic rate and RTT.
   - **Diverge from both** on two points: negotiation and switching are **per leg**, not per socket; and SP changes **are allowed while OPEN** via epochs. Linux DCCP forbids that (item 64), which is fine for two endpoints but not for a live relay tree.
83. **First controllers:** `static`, `rcp` (#47 P1), `tfrc` (CCID3-equivalent, reusing `gmtp/common/net/gmtp/mcc/` for the RX half, now on unicast legs too) and `cubic-rate`. A CCID2-like window controller is not recommended: it needs per-packet ack vectors on every leg (RFC 4341), which adds feedback overhead at relays [INF].
84. **Experiment plan addition (to section E):** a switching test. Mid-stream at t=30 s, switch `static`→`tfrc` and `tfrc`→`cubic-rate` on one leg of the 2-relay chain. Measure the rate discontinuity, data loss and stalls during the epoch handover, and confirm that the other legs are unaffected.

### G.7 Decision changes (continuing the list in F)
85. Decision 48 is narrowed: the choice is the flow's server policy plus hop-local relay policy, and clients only send MCC hints.
86. Decision 49 is refined: mid-connection switching per leg via epochs, started by the server or relay (not by clients). Is that needed in v0.5.0, or can it slip to v0.5.x?
87. Decision 50 is refined: GMTP_VERSION 2 adds a CC TLV area. Accept it, or stay with Option 1′ (no wire break)?
88. **New:** reconciliation priority per leg. Upstream/server priority (recommended, DCCP-like) or downstream priority?
89. **New:** switch semantics. Keep the rate and RTT and reset only the private state (TCP-like, recommended), or a fresh controller (DCCP-like)?
90. **New:** should relays be allowed to autoload CC modules (`request_module`, `CAP_NET_ADMIN`), or only built-ins (DCCP-like static table)?
91. **New:** MCC group rule. Should a client that lacks the group's MCC RX half be barred from becoming a reporter, or should the group fall back to `tfrc`?
92. **New:** keep `GMTP_SOCKOPT_UCC_TYPE` as a deprecated alias, or remove it in v0.5.0?
