# Pluggable congestion control for GMTP: CCID framework and algorithms

| | |
| --- | --- |
| Issue | [#47](https://github.com/leandromsales/gmtp/issues/47) (parent epic [#37](https://github.com/leandromsales/gmtp/issues/37)) |
| Status | Draft 3 (answers GMTP-REV review rounds 1 and 2 of PR #137), for GMTP-CTO implementation and GMTP-REV review |
| Baseline | `main` at `67c9ba237` (portable `core/` of #61, IPv6 of #63, HAL contract 0.2 of ADR-0001, `libgmtp` of #64 merged with PR #136) |
| Related | #60 (ADR-0001), #61 (`core/`), #62 (GMTP over UDP), #64 (`libgmtp`), #65 (`relayd`), #71 (kernel on `core/`), #40 (MoQ/QUIC baseline), #44 (fairness protocol), #45 (control overhead) |
| Language | Normative text uses the key words of [RFC2119] and [RFC8174] when, and only when, they appear in all capitals |

This document specifies how GMTP selects, negotiates and runs one of several congestion controllers, in the style of the DCCP Congestion Control IDentifiers (CCIDs) of [RFC4340]. It defines five controllers for live media over GMTP's rate-based multicast and relay architecture, the portable interface that implements them once in `core/` for the Linux kernel, `libgmtp` and `relayd`, the socket options and session configuration that choose a controller when a socket is created, and the backward-compatible signalling on native GMTP and on GMTP over UDP.

Every number, equation and constant attributed to an external source below was read from the source listed in Section 15 on 2 December 2026. Numbers that this document chooses for GMTP are marked **[GMTP choice]**; they are hypotheses for the benchmark of Section 11, not results.

## Contents

1. [Scope, goals and non-goals](#1-scope-goals-and-non-goals)
2. [What GMTP runs today](#2-what-gmtp-runs-today)
3. [Taxonomy and selection matrix](#3-taxonomy-and-selection-matrix)
4. [Common model: hops, roles, signals and fixed-point arithmetic](#4-common-model-hops-roles-signals-and-fixed-point-arithmetic)
5. [Algorithm specifications](#5-algorithm-specifications)
6. [Portable `core/` interface: `gmtp_cc_ops` and the CCID registry](#6-portable-core-interface-gmtp_cc_ops-and-the-ccid-registry)
7. [Selection at socket creation](#7-selection-at-socket-creation)
8. [Handshake negotiation and wire signalling](#8-handshake-negotiation-and-wire-signalling)
9. [Relay and multicast-tree aggregation](#9-relay-and-multicast-tree-aggregation)
10. [Shared structures for upstreaming (Linux)](#10-shared-structures-for-upstreaming-linux)
11. [Verification and comparative benchmark plan](#11-verification-and-comparative-benchmark-plan)
12. [Security considerations](#12-security-considerations)
13. [Implementation plan](#13-implementation-plan)
14. [Open questions](#14-open-questions)
15. [References](#15-references)

## 1. Scope, goals and non-goals

### 1.1 Scope

GMTP has two kinds of rate loop (issue #47, design comments of 22 Nov 2026):

1. **GMTP-MCC**, on the multicast leg between a relay (or server) and its clients. Elected *reporters* compute a TFRC rate and send it in FEEDBACK packets; the relay sets the rate of the leg from those reports.
2. **GMTP-UCC**, on the unicast legs between server and relay and between relays. The relay advertises a rate upstream in the `transm_r` field of the REGISTER and ACK packets it sends (Section 2.2), and the upstream sender paces to `min(tx_max_rate, transm_r)`.

This document makes the controller of each leg pluggable. A **CCID** names the algorithm that turns congestion signals (loss, delay, ECN marks, delivery rate) into an allowed sending rate for one leg of one flow.

### 1.2 Goals

1. **G1, backward compatibility.** A GMTP node built from this specification and left at its defaults sends exactly the bytes that the current code sends, and interoperates with every deployed GMTP v1 node. CCID-0 is the current behaviour, bit for bit (Section 5.1). A peer that does not understand the new signalling is treated as CCID-0.
2. **G2, one implementation.** Every controller is written once in `core/`, in freestanding C11 that passes the hygiene rules R1 to R9 of ADR-0001 (`docs/architecture/multi-os.md`, Section 9): no floating point, no 64-bit `/` or `%` (64-bit division only through `gmtp_hal_div64_u64()`), no writable global or static data, no dynamic allocation on the per-packet path, no dependency on `net/ipv4/tcp_*`.
3. **G3, coverage of live media.** The set of controllers covers the regimes a live service meets: the legacy GMTP controller, a smooth TCP-friendly equation-based controller, a high-speed loss-based controller, a model-based pacing controller and a delay-based, L4S-capable low-latency controller (Section 3).
4. **G4, selection at socket creation.** The application chooses the controller before the connection starts: `setsockopt()` before `connect()`/`listen()` in the Linux kernel, a session configuration in `libgmtp`, a configuration key in `relayd` (Section 7).
5. **G5, specified like an IETF congestion controller.** Each CCID states its source, its parameters and its expected behaviour against standard TCP, following the guidelines of [RFC9743] (BCP 133) for specifying new congestion control algorithms, so that the benchmark of Section 11 can test those claims.
6. **G6, measurable.** Every controller exports the same telemetry, aligned with the Prometheus metrics of `relayd` (#65), so that the comparison of Section 11 uses one instrument.

### 1.3 Non-goals

1. Changing the 36-octet GMTP v1 fixed header or the layout of any existing packet type. The new signalling lives in a new native control packet type, `GMTP_PKT_CC` (21), in a header extension of native ACK and FEEDBACK only, and in a shim option on GMTP over UDP (Section 8).
2. Coupling GMTP to `tcp_congestion_ops`, to the TCP pacing code or to any TCP source file. Section 10 is a design note for a future upstream submission, as #47 requires.
3. Adaptive bitrate (ABR) selection. Controllers produce an allowed rate; the application or the edge gateway chooses renditions.
4. Changing the reporter election, the relay discovery or the GMTP state machine, except where Section 9 says how a relay prefers reporters that support the flow's CCID.
5. Kernel version changes. #47 forbids them; the kernel adapter keeps using `gmtp_compat.h`.

### 1.4 Relation to other issues

| Issue | Relation |
| --- | --- |
| #47 | This document is the design document of its acceptance item 1 and the "Shared structures for upstreaming" section of its item 5 (Section 10). The implementation is split into the child issues of Section 13 |
| #37 | Parent epic. The benchmark of Section 11 uses its scenarios (A1/A2, B1, C1 to C4) and metrics |
| #60 | ADR-0001 fixes the core language, the HAL contract and the hygiene rules this design obeys. Section 6.8 requests HAL 0.3 for ECN metadata |
| #61 | `core/` already holds GMTP-MCC (`core/cc/mcc/`) and GMTP-UCC (`core/cc/ucc/`). The framework is added next to them |
| #62 | `docs/spec/gmtp-over-udp.md` defines the shim options. Section 8.4 defines option type `0x85` and lists the amendments to that document |
| #64, #65 | `libgmtp` and `relayd` consume the framework through `core/`. Sections 7.2 and 7.3 define their configuration |
| #71 | The Linux kernel module moves onto `core/`. Until then, the kernel adapter of Section 7.1 calls the core controllers from `gmtp/common/net/gmtp` |
| #40, #44, #45 | Benchmark baselines, fairness rules and overhead instrumentation used in Section 11 |

## 2. What GMTP runs today

This section records the current behaviour that CCID-0 must keep. File and line references, here and in Section 8, are to `main` at `67c9ba237`; the kernel files cited did not change between `1ac4a244f` and `67c9ba237`. Kernel paths without a directory are relative to `gmtp/common/net/gmtp/` (`gmtp-inter/` holds the relay code); `ipv4.c` and `proto.c` are in `gmtp/host/net/gmtp/`.

### 2.1 Reporter (receiver side of GMTP-MCC)

`mcc_rx_send_feedback()` in `gmtp/common/net/gmtp/mcc/mcc_input.c`:

1. RTT average: `rx_avg_rtt = rtt_ewma(rx_avg_rtt, rx_rtt * 1000, 900)` when the sample is non-zero (`mcc_input.c:89-92`), where `rtt_ewma(avg, new, w) = avg ? (w*avg + (1000-w)*new)/1000 : new` (`gmtp/host/net/gmtp/gmtp.h`). The average is in microseconds; the sample has whole-millisecond resolution.
2. Receive rate: `rx_x_recv = rx_bytes_recv * 10^6 / delta_us` (`scaled_div32`), measured since the last feedback.
3. Loss event rate: `p = mcc_invert_loss_event_rate(rx_pinv)`, in parts per million, at least 100 ppm once a loss was seen (`MCC_SMALLEST_P = MCC_CALC_X_SPLIT / MCC_CALC_X_ARRSIZE = 50000 / 500`, `gmtp/common/net/gmtp/mcc/mcc_equation.c:20-22`; in `core/` the same value is `GMTP_MCC_SMALLEST_P` (`core/cc/mcc/mcc_equation.c:19`) and the public `GMTP_MCC_SMALLEST_P_PPM` (`core/include/gmtp/cc.h:18`)).
4. Rate: if `p > 0`, `new_rate = mcc_calc_x(s, rx_avg_rtt, p)` with the kernel function of `gmtp/common/net/gmtp/mcc/mcc_equation.c:620`, and `rx_max_rate = new_rate` only when `new_rate > 0` (`mcc_input.c:99-112`); otherwise `rx_max_rate = ~0U`, that is `0xFFFFFFFF` ("no limit", `mcc_input.c:113-119`).
5. The reporter sends FEEDBACK (and ACK) with `transm_r = rx_max_rate` (`gmtp/common/net/gmtp/output.c:126`).

`mcc_calc_x(s, R, p)` (kernel) and its `core/` copy `gmtp_mcc_calc_x()` (`core/cc/mcc/mcc_equation.c:556-576`; R in microseconds, `core/include/gmtp/cc.h:21-23`), both adapted from the Linux DCCP lookup, return `s * 10^12 / (R * f(p))` bytes per second, where `f(p) * 10^6` is read from a 500 x 2 table of the simplified TFRC function `f(p) = sqrt(2p/3) + 12 * sqrt(3p/8) * p * (1 + 32 p^2)`, the equation of [RFC5348] Section 3.1 with `t_RTO = 4R` and `b = 1`. The table is indexed with `p / 100 - 1` (or `p / 2000 - 1` above 5 %), rounded down and not interpolated, so the rate is overestimated between table points: by up to 41.2 % at `p = 199` ppm, 22.5 % at 150 ppm and 4.9 % at 1 099 ppm (GMTP-REV review of PR #137, finding 4). CCID-0 keeps this table bit for bit; CCID-1 does not use it (Section 5.2.2).

### 2.2 Relay (GMTP-MCC aggregation and GMTP-UCC)

1. For every FEEDBACK (`gmtp_inter_feedback_rcv()`, `gmtp-inter/input-inter.c:582-606`): if `transm_r > 0`, `nfeedbacks++` and `sum_feedbacks += transm_r` (both `unsigned int`); and, for every FEEDBACK, `clients_rtt = rtt_ewma(clients_rtt, now_ms - orig_tstamp, 900)` (`input-inter.c:596-604`).
2. Every `4 * (server_rtt + clients_rtt)` ms (`gmtp_mcc_interval()`), `mcc_timer_callback()` (`gmtp-inter/mcc-inter.c`) sets `required_tx = round(sum_feedbacks / nfeedbacks)` if reports arrived, else `required_tx / 2`, with a floor of `round(transm_r / 8)` (`mcc-inter.c:78-79`), then clears the sums. The relay delays forwarded DATA so that the leg does not exceed `required_tx` (`gmtp_inter_mcc_delay()`, `mcc-inter.c:13-37`); it never drops media for rate reasons.
3. GMTP-UCC: `gmtp_ucc_equation()` (`gmtp-inter/ucc.c`) computes the RCP update but sets `delta = 0`, so the per-relay rate `ucc_rx` stays at its initial 10 % of a constant `capacity` of 125 000 000 B/s (#47 comment of 22 Nov 2026, Section 3). The relay advertises `transm_r = min(ucc_rx, rcv_tx_rate)` upstream in the REGISTER it builds (`gmtp_inter_build_register()`, `gmtp-inter/build.c:572`) and in its ACK (`gmtp_inter_build_ack()`, `build.c:637`). In a REGISTER_REPLY that it forwards downstream it only clamps `transm_r` to `ucc_rx` (`input-inter.c:462-463`); a REGISTER_REPLY that it builds itself copies `entry->transm_r` (`build.c:214`).
4. `ucc_type` is a 2-bit field of REGISTER_REPLY and ROUTE_NOTIFY: `GMTP_DELAY_UCC` (0, default) or `GMTP_MEDIA_ADAPT_UCC` (1).
5. Reporters are named by the relay in REQUESTNOTIFY: `max_nclients = new_reporter(entry)` (`input-inter.c:75` and `:100`) is `kreporter = GMTP_REPORTER_DEFAULT_PROPORTION - 1 = 5` (`gmtp-inter.c:432`) when `nclients % GMTP_REPORTER_DEFAULT_PROPORTION == 0` (`mcc-inter.h:28-32`, proportion 6), else 0; the client is added with that value (`input-inter.c:117-123`) and the REQUESTNOTIFY carries it (`build.c:117-121`). The first client and then one client in every six becomes a reporter, so a leg has about one reporter per six clients while no reporter leaves. A client whose reporter never answers also promotes itself with ELECT_RESPONSE `GMTP_ELECT_AUTO` (`gmtp-inter.c:210-226`, `gmtp_inter_elect_resp_rcv()` at `input-inter.c:640-665`).

Two properties of the mean in item 2 matter for the design. A reporter that saw no loss reports `0xFFFFFFFF`, and adding it to a 32-bit `sum_feedbacks` wraps. And a mean lets one congested receiver be outvoted by uncongested ones. CCID-0 keeps both (bit-for-bit rule); CCIDs 1 to 4 aggregate towards the most constrained representative receiver, with a floor (Section 9).

### 2.3 Server

On ACK or FEEDBACK (`input.c:629-658`): `new_tx = transm_r`, floored at `round(tx_media_rate / 4)` (`input.c:645-651`), and `tx_ucc_rate = min(tx_max_rate, new_tx)`. `gmtp_flush_write_queue()` (`output.c`) paces with a jiffies-based token bucket. Under CCIDs 1 to 4 the same floor applies as the leg floor `rate_min` (Section 9.4).

### 2.4 Portable core today

`core/include/gmtp/cc.h` exports `gmtp_mcc_calc_x()`, `gmtp_mcc_init/update/on_no_loss()` and `gmtp_ucc_update()`. Two of them differ from the kernel on purpose (#61): `gmtp_ucc_update()` applies the documented RCP `delta` instead of 0, and `gmtp_mcc_on_no_loss()` doubles the rate up to `2 * x_recv` (the slow start of [RFC3448]) instead of reporting "no limit". CCID-0 (Section 5.1) therefore does not call those two functions on its default path.

## 3. Taxonomy and selection matrix

### 3.1 Families considered

| Family | Representative (verified source) | Congestion signal | Fit for GMTP live media |
| --- | --- | --- | --- |
| Equation-based, TCP-friendly | TFRC [RFC5348], TFRC-SP [RFC4828], DCCP CCID 3 [RFC4342] and CCID 4 [RFC5622], TFMCC [RFC4654] | Loss event rate, RTT, receive rate | Native fit: rate-based, receiver-computed, smooth; GMTP-MCC already is TFRC. TFMCC shows how to run it over multicast with a current limiting receiver |
| Loss-based, high-speed window | CUBIC [RFC9438] | Loss (and classic ECN) | Useful on high bandwidth-delay paths (relay trunks). Needs adaptation from a per-ACK window to a per-feedback rate |
| Loss-based, high-speed window | HighSpeed TCP [RFC3649] | Loss | Response function `W = 0.12 / p^0.835` targets windows up to 83 000 segments at `p = 10^-7`; a rate-limited live source rarely sits in that regime |
| Loss-based, high-speed window | H-TCP [LEITH-HTCP], [HTCP-DRAFT] | Loss, time since last congestion | Increase depends on time since congestion, not on window; attractive for relays, but expired draft (2008) and no live-media evaluation |
| Model-based | BBR [BBR-DRAFT] | Delivery rate, minimum RTT, loss rate | Explicitly rate-based with pacing; matches GMTP's rate fields. Probing phases must be controlled for multicast |
| Delay-based, interactive media | SCReAM [RFC8298] and SCReAMv2 [SCREAMV2-DRAFT], NADA [RFC8698], GCC [GCC-DRAFT] | One-way delay variation, loss, ECN | Designed for live real-time media; low queueing delay; must coexist with loss-based flows |
| Scalable, L4S | L4S architecture [RFC9330], identifier [RFC9331], DualQ coupled AQM [RFC9332], DCTCP response [RFC8257] | CE marks on ECT(1) | Very low queueing delay where the network deploys L4S AQMs; needs ECN in both directions |
| Router-assisted rate | RCP (GMTP-UCC today), XCP | Relay-measured capacity and queue | Already GMTP-UCC. Its repair (P1 to P3 of the #47 comment) is tracked in #47 and is orthogonal to the CCID framework |
| Pure loss-based AIMD window (Reno) | — | Loss via per-packet ACK clock | Rejected: GMTP receivers do not acknowledge every packet; the multicast leg only has reporter feedback |

### 3.2 Selection matrix

| CCID | Name | Based on | Target regime | Queueing delay | Smoothness | High-BDP throughput | TCP coexistence | Default use |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 0 | `legacy` | Current GMTP-MCC + GMTP-UCC (Section 2) | Reproducing published results; any v1 peer | Uncontrolled (loss-driven) | As today | Limited (static UCC cap, 32-bit rates) | As today | **Default** |
| 1 | `tfrc-sp` | TFRC [RFC5348] with the TFRC-SP loss rules [RFC4828] and a TFMCC-style limiting receiver [RFC4654] | General Internet live video and audio; multicast trees with heterogeneous receivers | Loss-driven | High (equation, one update per RTT) | Moderate | TCP-friendly by construction | Recommended for public Internet trees |
| 2 | `cubic` | CUBIC [RFC9438] in the rate domain | Operator trunks, inter-relay legs, high bandwidth-delay paths | Loss-driven (fills buffers) | Medium | High | Reno-friendly region of RFC 9438 | Relay trunks |
| 3 | `bbr` | BBR [BBR-DRAFT] model | Paths with shallow buffers, random loss or policers; operator networks | Low to moderate (paces at estimated bandwidth) | Medium (probing cycles) | High | Bounded by BBR loss and headroom rules; to be measured against TCP CUBIC and BBR (#44) | Managed networks after the benchmark |
| 4 | `lowlat` | NADA [RFC8698] rate law, GCC loss rule [GCC-DRAFT], SCReAMv2/DCTCP L4S response [SCREAMV2-DRAFT], [RFC8257] | Interactive and low-latency live (remote production, telepresence); L4S networks | Low (targets queueing delay; very low with an L4S AQM) | High | Moderate | Delay warping and the loss rule keep a share against loss-based flows | Low-latency profiles |
| 5..127 | reserved | — | Future GMTP-defined controllers, assigned by a change to this document | | | | | |
| 128..254 | experimental | — | Local and research controllers (Section 3.3); never on by default; Linux requires `CAP_NET_ADMIN` | | | | | |
| 255 | reserved | — | Never selected; MUST NOT appear on the wire | | | | | |

### 3.3 Algorithms left out of CCIDs 1 to 4, and why

1. **HighSpeed TCP [RFC3649].** Its modified response function only applies above `Low_Window = 38` segments and was set for `High_Window = 83000` segments at `High_P = 10^-7`. A live source is application-limited at its media rate and spends its time below or around that rate, where HighSpeed TCP behaves as standard TCP; above it, the decrease factor `b(w)` shrinks as the window grows, which in a multicast tree delays the response to the slowest receiver. Its useful idea (a smaller reduction on large windows) is already present in CUBIC's `beta_cubic = 0.7`. Experimental CCID **128** (`exp-hstcp`) is reserved for a benchmark cell; no implementation issue is opened now.
2. **H-TCP [HTCP-DRAFT], [LEITH-HTCP].** The increase `alpha = 1 + 10 (Delta - Delta_L) + 0.5 (Delta - Delta_L)^2` after `Delta_L` (at least 1 s) since the last congestion event is time-based and therefore maps well to rate updates; the draft's optional RTT scaling uses `RTT_ref = 100 ms`. (The 2008 draft uses the coefficient 0.5 shown here; a benchmark cell MUST state which published variant it uses.) The Linux module additionally adapts the decrease factor to `RTT_min / RTT_max` within [0.5, 0.8] (`net/ipv4/tcp_htcp.c`, `BETA_MIN`, `BETA_MAX`). It was not standardised and has no live-media evaluation, so it is experimental CCID **129** (`exp-htcp`), a benchmark cell only.
3. **SCReAM as a whole [RFC8298], [SCREAMV2-DRAFT].** SCReAM is self-clocked on per-packet RTP feedback; GMTP has no per-packet acknowledgement on the multicast leg. CCID-4 takes its L4S response and its LEDBAT-style queue-delay estimate, not its window.
4. **GCC delay controller as a whole [GCC-DRAFT].** Its Kalman arrival-time filter and adaptive threshold need per-packet arrival processing at the receiver and per-frame grouping; CCID-4 uses its loss-based controller (Section 5.5.5) and leaves the arrival filter as an option for a later revision. The GCC draft expired in January 2017.
5. **Repairs of GMTP-UCC (RCP, RCP with the relay's flow count, XCP-style split).** They change how a relay computes its own capacity share, not the endpoint controller, and are tracked in #47 (comment of 22 Nov 2026, P1 to P3). Experimental CCIDs **130** to **132** are reserved for them if GMTP-CTO wants them selectable through this framework.

## 4. Common model: hops, roles, signals and fixed-point arithmetic

### 4.1 Hops and roles

A GMTP flow (one `flowname`) forms a tree. Each **leg** of the tree has one CC sender and one or more CC receivers:

| Leg | CC sender | CC receivers | Feedback today |
| --- | --- | --- | --- |
| Server -> relay (unicast) | server | relay | ACK / FEEDBACK with `transm_r` |
| Relay -> relay (unicast) | upstream relay | downstream relay | ACK with `transm_r` |
| Relay -> clients (multicast group, or unicast tree of GMTP-UDP Section 8.4) | relay | elected reporters (each represents up to `max_nclients` clients) | FEEDBACK with `transm_r`, `nclients` |
| Server -> clients (no relay, self-promoted client) | server | the client acting as relay | ACK / FEEDBACK |

Every leg runs one CCID instance per flow. Different legs of the same flow MAY run different CCIDs (Section 8.7). The allowed rate of a leg is propagated upstream exactly as today: a relay advertises `transm_r = min(rate allowed on its downstream legs, its own upstream limits)`, so the rate of the source is the minimum along the tree.

A CCID has two halves, as DCCP CCIDs have a sender half and a receiver half ([RFC4340] Section 10):

1. **TX half**, at the CC sender: turns feedback samples into an allowed rate and a pacing rate.
2. **RX half**, at the CC receiver: observes DATA packets (sequence number, the DATA `tstamp`, arrival time, ECN codepoint) and produces feedback samples.

### 4.2 Feedback sample

The RX half produces, and the TX half consumes, a `struct gmtp_cc_fb` (Section 6.2). Its wire form is the FEEDBACK element of Section 8.2.1. It carries, per feedback interval:

1. `interval_us`, the measurement interval;
2. `recv_rate`, the receive (delivery) rate in bytes per second, 64-bit;
3. `loss_event_rate_ppm`, the TFRC loss event rate `p` of [RFC5348] Section 5, scaled by 10^6;
4. `recv_pkts`, `lost_pkts`, raw counts in the interval;
5. `ce_pkts`, the number of CE-marked packets in the interval (0 when ECN is not available);
6. `qdelay_us`, the queueing-delay estimate: one-way delay minus the base delay (Section 4.4), or NADA's `x_curr` (CCID-4); `qdelay_raw_us`, the filtered queueing delay (CCID-4);
7. `owd_trend`, the signed change of the queueing delay per second, in microseconds per second;
8. `elapsed_us`, the receiver hold time between the DATA packet whose timestamp is echoed and the sending of the feedback (the `t_delay` of [RFC5348] Section 3.2.2);
9. `flags`: new loss event since the previous sample, application-limited, ECN valid, delay valid, `elapsed_us` valid, and two CCID-4 bits (Section 8.2.1);
10. `rtt_us`, measured by the TX half as `now - orig_tstamp - elapsed_us` (not carried in the element).

A legacy reporter only sends `transm_r`. The framework converts its FEEDBACK into a sample with `flags = GMTP_CC_FB_LEGACY` and `legacy_rate = transm_r`; every CCID MUST accept such samples as an upper bound on the rate of that receiver (Section 9.3).

### 4.3 Timestamps and RTT

GMTP v1 timestamps (`tstamp`, `orig_tstamp`) are 32-bit milliseconds (`gmtp_hal_now_ms32()`). RTT samples therefore have 1 ms resolution, which is adequate for the delay targets used below (10 ms and above) but coarse for BBR's minimum RTT on LAN paths shorter than 1 ms. This document does not change DATA packets (Section 8.1). A finer timestamp is an open question (Section 14).

### 4.4 One-way delay and base delay

The RX half computes for each DATA packet `d_fwd = (rx_ms32 - tstamp) mod 2^32`, read as a signed 32-bit value. It contains the unknown offset between the sender and receiver clocks, which cancels in `d_fwd - d_base`. The base delay `d_base` is the minimum of `d_fwd` over the last 10 one-minute intervals, kept as 10 per-minute minima: the base-delay history of LEDBAT ([RFC6817] Section 2.4.2 gives the algorithm; Section 2.5 says `BASE_HISTORY` "SHOULD be 10"), whose queue-delay estimate SCReAM also uses ([RFC8298], [SCREAMV2-DRAFT]). NADA describes the same estimator ([RFC8698] Section 5.1.1). `qdelay = d_fwd - d_base`, never negative.

### 4.5 Fixed-point conventions (normative for `core/`)

| Quantity | C type | Unit / scale |
| --- | --- | --- |
| Absolute time | `uint64_t` | nanoseconds of `gmtp_hal_now_ns()`, passed in as `now_ns` |
| RTT, delays, intervals | `uint32_t` | microseconds (wraps after about 71 minutes; never used for absolute time) |
| Rates | `uint64_t` | bytes per second. The 32-bit `transm_r` wire field saturates at `0xFFFFFFFF` |
| Probabilities and ratios | `uint32_t` | parts per million (10^6 = 1.0), as `p_ppm` in `core/cc/mcc` |
| Gains and factors | `uint32_t` | Q16 (65536 = 1.0), always below 2^18 |
| Virtual windows (CCID-2) | `uint64_t` | segments in Q10 (1024 = one segment) |
| CUBIC time | `uint64_t` | units of 2^-10 s |
| Signed trends | `int32_t` / `int64_t` | microseconds per second |

Q16 constants used in Section 5 (rounded to nearest):

| Value | Q16 | Use |
| --- | --- | --- |
| 0.7 | 45875 | CUBIC `beta_cubic` [RFC9438]; BBR `Beta` [BBR-DRAFT]; SCReAMv2 `BETA_LOSS` [SCREAMV2-DRAFT] |
| 0.529412 (= 3 x 0.3 / 1.7) | 34696 | CUBIC Reno-friendly `alpha_cubic` |
| 0.85 | 55706 | CUBIC fast-convergence factor `(1 + 0.7) / 2`; BBR cruise headroom `1 - 0.15` |
| 1.5 | 98304 | CUBIC target upper bound |
| 2.77 | 181535 | BBR `StartupPacingGain` |
| 0.5 | 32768 | BBR `DrainPacingGain`, `ProbeRTTCwndGain` |
| 0.90 | 58982 | BBR ProbeBW_DOWN pacing gain |
| 1.25 | 81920 | BBR ProbeBW_UP pacing gain; full-bandwidth growth test |
| 0.99 | 64881 | BBR pacing margin (1 %) |
| 1.05 | 68813 | GCC loss-based increase |
| 0.0625 (1/16) | 4096 | DCTCP / SCReAMv2 EWMA gain `g` |

CUBIC's `C = 0.4` is stored in Q10 as 410 (Section 5.3.2).

Helper functions, in `core/cc/cc_math.c` or `static inline` in `core/include/gmtp/cc.h`, all with the `gmtp_` prefix (R9):

1. `gmtp_cc_mul_q16(uint64_t x, uint32_t g)` returns `floor(x * g / 65536)` without a 128-bit product: `(x >> 16) * g + (((x & 0xFFFF) * g) >> 16)`. Precondition `g < 2^18`; the result saturates to `UINT64_MAX` when `x >= 2^62` (below that bound the first product is below 2^64). No division.
2. `gmtp_cc_div64(uint64_t a, uint64_t b)` returns `b ? gmtp_hal_div64_u64(a, b) : UINT64_MAX`.
3. `gmtp_cc_muldiv64(uint64_t a, uint32_t b, uint32_t c)` returns `floor(a * b / c)` for `c > 0` (precondition: `b` and `c` below 2^32, enforced by the types): `q = a / c` and `r = a - q * c` through `gmtp_hal_div64_u64()`, then the saturating sum of `q * b` and `(r * b) / c`. Because `r < c < 2^32`, `r * b` fits in 64 bits and the second term is at most `b - 1`. The product `q * b` is formed by splitting `q` (`qh = q >> 32`, `ql = q & 0xFFFFFFFF`): `mid = qh * b` and `lo = ql * b` both fit in 64 bits; the product overflows if `mid >= 2^32` or if `lo > UINT64_MAX - (mid << 32)`. That test uses only 32-bit shifts, 32x32 multiplies and a compare: no 128-bit type, no 64-bit `/` or `%`, and no compiler builtin (so it is defined on a 32-bit freestanding build). If the product overflows, or if a saturating add of the second term would exceed `UINT64_MAX` (`second > UINT64_MAX - prod`), the function returns `UINT64_MAX`. Both saturations are exact: the true quotient is then at least `2^64`. The add can overflow even when the product does not; for example `a = 0xAAAAAAAAAAAAAAAB`, `b = 3`, `c = 2` gives `q * b = UINT64_MAX` and a second term of 1 (verified by GMTP-CRO for this revision; the tests of Section 11.1 item 1 include this case and the product-overflow boundary). No `%` operator. `int64_t gmtp_cc_smuldiv64(int64_t a, uint32_t b, uint32_t c)` is the signed wrapper (used by NADA): it applies `gmtp_cc_muldiv64()` to `|a|` (with `|INT64_MIN|` handled as `2^63`), restores the sign, rounds towards zero and saturates to `INT64_MAX` or `INT64_MIN`.
4. `gmtp_cc_isqrt64(uint64_t x)`: bitwise integer square root (32 iterations, no division).
5. `gmtp_cc_icbrt64(uint64_t x)`: bitwise integer cube root, 22 iterations of 3 bits, exact `floor(cbrt(x))` for every 64-bit `x`, no division, no recursion.
6. `gmtp_cc_ewma_q16(uint64_t avg, uint64_t sample, uint32_t g)`: `avg + g * (sample - avg)` in Q16, with the sign handled explicitly.
7. `gmtp_cc_minmax_*`: windowed running minimum and maximum keeping 3 samples, the algorithm credited to Kathleen Nichols in Linux `lib/win_minmax.c`, written from its description for `uint64_t` values and `uint64_t` time.
8. `gmtp_cc_exp_neg_q16(uint32_t x_q16)`: `exp(-x)` for `x` in [0, 8) from a `const` table of 129 entries (step 1/16) with linear interpolation, 0 for `x >= 8`. Used only by NADA's delay warping (Section 5.5.2).

Every helper has unit tests against values computed offline (Section 11.1), with the accuracy bounds of Section 11.2.

## 5. Algorithm specifications

Each subsection lists the source, the TX half, the RX half, the parameters (with their `gmtp_cc_params` names, Section 6.3) and the GMTP adaptations. Defaults marked **[source]** come from the cited document; **[GMTP choice]** marks values chosen here.

### 5.1 CCID-0: `legacy` (default)

**Definition.** CCID-0 is the behaviour of Section 2, unchanged. It is selected when the application does nothing, when the peer does not support the signalling of Section 8, or when negotiation fails without the strict flag (Section 7.1.4).

1. **RX half (reporter):** exactly Section 2.1: TFRC loss history of the kernel MCC code, `rtt_ewma(..., 900)`, `mcc_calc_x()`, `0xFFFFFFFF` when no loss was seen, FEEDBACK with `transm_r` only. No FEEDBACK element of Section 8.2.1 is ever sent.
2. **TX half on the multicast leg (relay):** exactly Section 2.2 items 1 and 2, including the 32-bit `sum_feedbacks` and its wrap, the mean, the halving without feedback and the floor at `transm_r / 8`.
3. **TX half on unicast legs:** exactly Section 2.2 item 3 and Section 2.3: UCC with `delta = 0` by default, the server floor at `tx_media_rate / 4`, `tx_ucc_rate = min(tx_max_rate, new_tx)`.
4. **Parameter `ucc_mode`:** `0 = static` (default, today's `delta = 0`) or `1 = rcp` (the documented RCP update of `core/cc/ucc`, `gmtp_ucc_update()`). Mode 1 is a local choice of the relay; it does not change the wire and therefore does not need negotiation.
5. **Golden traces.** The implementation issue (Section 13, issue A) MUST record, before any refactoring, packet traces of the A1 scenario of #37 (binary-tree fairness) on `main`, and MUST show that the CCID-0 build produces identical `transm_r` sequences for identical inputs (replayed through the core unit-test harness) and byte-identical packets on the wire.

Rationale for keeping the defects: the published GMTP results (Sales 2014, 2017) were obtained with this behaviour; CCID-0 is the reference arm of every comparison in Section 11. Fixes belong to new CCIDs.

### 5.2 CCID-1: `tfrc-sp`

**Sources.** TFRC [RFC5348]; the small-packet variant TFRC-SP [RFC4828] and its use in DCCP CCID 4 [RFC5622]; the multicast limiting-receiver idea of TFMCC [RFC4654]. Experimental status of TFRC-SP is noted in Section 12.

#### 5.2.1 RX half (each reporter, and the downstream end of a unicast leg)

1. **Loss detection and history** as [RFC5348] Section 5: a packet is lost when at least `NDUPACK = 3` packets with higher sequence numbers have arrived; losses within one RTT of the start of a loss event belong to that event; the loss intervals `I_0 .. I_8` are averaged with the weights `1, 1, 1, 1, 0.8, 0.6, 0.4, 0.2` (`n = 8`) of Section 5.4, with history discounting optional. The weights are kept in Q16 in a `const` table. The existing loss-history code of `gmtp/common/net/gmtp/mcc/` is moved into `core/cc/ccid1/` as part of issue B.
2. **TFRC-SP loss-interval rule** ([RFC4828] Sections 3, 4.4 and 4.6, [RFC5622] Section 6.1): for a loss interval of at most two round-trip times with `N` data packets of which `K` were lost or marked, the interval length is `N/K` instead of `N`, so the loss event rate follows the actual packet drop rate under heavy congestion instead of counting one event per RTT.
3. **Newest interval** ([RFC4828] Section 3): because the length of a short current interval can go up or down as packets arrive, the average loss interval includes the current interval `I_0` only if more than two round-trip times have passed since the beginning of that interval (in addition to the RFC 5348 rule that `I_0` is used only when it increases the average).
4. **Receive rate** `X_recv` over the last feedback interval, 64-bit.
5. **Feedback** at least once per RTT and immediately on a new loss event ([RFC5348] Section 6.2), as the FEEDBACK element of Section 8.2.1 with `loss_event_rate_ppm`, `recv_rate` and `elapsed_us`. The legacy `transm_r` of the same packet carries the receiver's own equation rate (Section 8.2.2).

#### 5.2.2 TX half

1. **Equation** ([RFC5348] Section 3.1): `X_Bps = s / (R * f(p))`, `f(p) = sqrt(2*b*p/3) + 12 * sqrt(3*b*p/8) * p * (1 + 32*p^2)`, with `b = 1` and `t_RTO = 4R`. CCID-1 MUST NOT use the floor-indexed table of `gmtp_mcc_calc_x()` (Section 2.1: up to 41.2 % too high). It computes `f(p)` directly in fixed point, with `p` in ppm (1..10^6), `R` in microseconds and every 64-bit division through `gmtp_cc_div64()`:

```c
/* f(p) in Q20, p in ppm. All intermediate values fit in 64 bits for p <= 1e6. */
t1  = gmtp_cc_isqrt64(gmtp_cc_div64((uint64_t)p << 41, 3000000));     /* sqrt(2p/3)  */
t2  = gmtp_cc_isqrt64(gmtp_cc_div64((uint64_t)3 * p << 40, 8000000)); /* sqrt(3p/8)  */
pq  = gmtp_cc_div64((uint64_t)p << 20, 1000000);                       /* p in Q20    */
g   = (1u << 20) + 32 * ((pq * pq) >> 20);                             /* 1 + 32 p^2  */
F   = t1 + ((12 * ((t2 * pq) >> 20) * g) >> 20);                       /* f(p) Q20    */
X   = gmtp_cc_div64(((uint64_t)s * 1000000) << 20, (uint64_t)R * F);   /* B/s         */
```

   For `s <= 65535`, `R < 2^32` us and `1 <= p <= 10^6` no intermediate value exceeds 2^64 (`s * 10^6 * 2^20 < 2^56`; `F < 2^28`, so `R * F < 2^60`). A replay of this exact integer algorithm against the floating-point `f(p)` over 449 175 combinations (`p` = 1..2 999 ppm in steps of 1 and 3 000..10^6 in steps of 37; `R` = 1 ms, 10 ms, 100 ms, 1 s and 4 000 s; `s` = 64, 1460 and 65 535) gave a largest error of 0.13 % wherever the absolute error exceeded 1 B/s (computed by GMTP-CRO for this revision; the test of Section 11.1 item 2 repeats it). `gmtp_mcc_calc_x()` and its table stay unchanged for CCID-0.
2. **TFRC-SP segment size** ([RFC4828] Section 3): the equation is evaluated with the nominal segment size `s = 1460` bytes **[source]** (reduced to the path MSS when that is known to be smaller) and the result is reduced by the header overhead: `X = X_nominal * s_true / (s_true + H)` ([RFC4828] Section 3 and 4.2), where `s_true` is the average payload size of the flow. RFC 4828 sets `H` to the constant 40 bytes and allows "a more precise estimate of H". GMTP's real overhead is larger than 40, so `H = 40` would overestimate X: CCID-1 uses the actual per-encapsulation value **[GMTP choice]**: `H = IP header + 36 (GMTP fixed header) + 4 (DATA variable part)`, that is 60 octets for native GMTP over IPv4 and 80 over IPv6, plus 8 (UDP) and the shim (at least 8 octets) over GMTP-UDP: at least 76 octets over IPv4 and 96 over IPv6. Parameter `header_h` (0 = computed this way) overrides it.
3. **Minimum interval** ([RFC4828] Section 4.3, [RFC5622] Section 5): TFRC-SP limits the sender to at most one packet per 10 ms. Parameter `min_interval_us` (default 0 = disabled **[GMTP choice]**, 10 000 to follow the RFC). With the default the controller follows the TFRC-SP loss rules but not this pacing limit; live video sends bursts of packets per frame and a 10 ms floor would cap a 1460-byte flow at 146 kB/s. Implementations MUST report the configured value in the metrics so that a benchmark cell states which variant it ran.
4. **Rate update** ([RFC5348] Section 4.3): `X = max(min(X_Bps, recv_limit), s / t_mbi)` with `t_mbi = 64 s` **[source]**, where `recv_limit` is `2 * X_recv` (or the maximum of the receive-rate set while data-limited, Section 4.4 of the RFC). The leg floor `rate_min` of Section 9.4 then applies.
5. **Initial rate** ([RFC5348] Section 4.2): `W_init / R` with `W_init = min(4*s, max(2*s, 4380))` bytes, before the first feedback; slow start doubles up to `2 * X_recv` until the first loss.
6. **No-feedback timer** ([RFC5348] Section 4.4): expires after `max(4R, 2*s/X)`; on expiry the allowed rate is halved (never below `s / t_mbi`, and never below the leg floor of Section 9.4).
7. **RTT.** `R` is the RTT sample corrected by the receiver's hold time, `now - orig_tstamp - elapsed_us` ([RFC5348] Section 3.2.2, `t_delay`; Section 8.2.1).
8. **Multicast leg, limiting receiver** (after [RFC4654] Section 3): the TX half keeps, per confirmed reporter slot (Section 9), the most recent `(p, R, X_recv)` and computes for each the equation rate; the rate of the leg is the minimum over non-stale, non-excluded slots (Section 9.4). The reporter with the minimum is the leg's *current limiting receiver* (CLR) and is exported in the metrics. The TFMCC feedback suppression is not needed because GMTP already limits feedback to the elected reporters.
9. **Unicast legs.** The TX half of a relay or server on a unicast leg uses the same equation with the downstream end's samples.

#### 5.2.3 Parameters

`min_interval_us` (0), `s_nominal` (1460), `header_h` (0 = per encapsulation), `tfrc_n` (8, fixed), `ndupack` (3, fixed), `t_mbi_s` (64), `fb_interval_ms` (0 = once per RTT).

### 5.3 CCID-2: `cubic`

**Source.** CUBIC [RFC9438] (obsoletes [RFC8312]), HyStart++ [RFC9406] for slow start. CUBIC is defined on a congestion window clocked by ACKs; GMTP has periodic feedback, so CCID-2 runs CUBIC on a **virtual window** and converts it to a rate.

#### 5.3.1 Virtual window

`W = X * R / s` segments (Q10), with `X` the allowed rate, `R` the smoothed RTT and `s` the mean packet size; the rate is recovered as `X = W * s / R`. Each feedback sample is one integration step of duration `t_step = interval_us`.

#### 5.3.2 Window growth ([RFC9438] Section 4)

1. Constants: `C = 0.4` **[source]** (Q10: 410), `beta_cubic = 0.7` **[source]** (Q16: 45875), `alpha_cubic = 3 * (1 - beta_cubic) / (1 + beta_cubic)` (Q16: 34696).
2. On a congestion event: `W_max = W` (with fast convergence ([RFC9438] Section 4.7): if `W < W_max_prev`, `W_max = W * (1 + beta_cubic) / 2`), then `W = max(W * beta_cubic, 2)`; `K = cbrt((W_max - W) / C)` computed with `gmtp_cc_icbrt64()` on the window in Q10 and time in units of 2^-10 s.
3. Growth: target `W_cubic(t) = C * (t - K)^3 + W_max`, with `t` the time since the event plus one RTT (as in [RFC9438] Section 4.2). The time offset `|t - K|` is clamped to 2^17 time units (128 s) before cubing so that the product fits in 64 bits **[GMTP choice]**. The target is clamped to `[W, 1.5 * W]` ([RFC9438] Section 4.2).
4. Reno-friendly region ([RFC9438] Section 4.3): `W_est += alpha_cubic * segments_delivered / W` per step, using `recv_rate * t_step / s` as the segment count; once `W_est >= cwnd_prior` (the window when the last congestion event set `ssthresh`), `alpha_cubic` becomes 1 (Q16: 65536), as the RFC says the sender SHOULD; if `W_cubic < W_est`, `W = W_est`.
5. One step per feedback: `W` moves toward the target by the amount the RFC would add over the ACKs of `t_step` (`(target - W) / W` per segment), integrated over the delivered segments.

#### 5.3.3 Congestion events and slow start

1. A congestion event is a feedback with a new loss event, or with `ce_pkts > 0` when ECN is negotiated (classic ECN response, [RFC3168]). At most one reduction per RTT.
2. Slow start ([RFC9438] Section 4.10) uses HyStart++ ([RFC9406]) on the RTT samples of the feedback: the delay-increase test over rounds and the Conservative Slow Start phase. Rounds are one RTT of feedback.
3. No-feedback timer as CCID-1 item 5.2.2.6.
4. On the multicast leg the virtual window is computed from the minimum-rate reporter (Section 9.2); per-reporter state is not kept beyond the slot table.

#### 5.3.4 Parameters

`cubic_c_q10` (410), `cubic_beta_q16` (45875), `fast_convergence` (1), `hystart` (1).

### 5.4 CCID-3: `bbr`

**Source.** BBR, [BBR-DRAFT] (draft-ietf-ccwg-bbr-07, 2 November 2026, intended status Experimental). The Linux implementation `net/ipv4/tcp_bbr.c` is BBRv1 and is cited only for the shape of the code; CCID-3 follows the draft. BBR is already rate-based (its main output is a pacing rate), so the mapping to GMTP is direct; its congestion window becomes an in-flight bound that GMTP can only enforce approximately (item 5.4.4). Every departure from the draft is marked **[GMTP choice]** below and reported in the metrics.

#### 5.4.1 Model inputs from feedback

1. **Delivery rate sample:** `recv_rate` of each FEEDBACK element. The sample is marked application-limited when the sender was not sending at its pacing rate during the interval (the sender's own `app_limited` flag, set when the media queue was empty; [BBR-DRAFT] delivery-rate sampling).
2. **`BBR.max_bw`:** windowed maximum of non-application-limited samples (and of application-limited samples larger than the current maximum) over `MaxBwFilterLen = 2` ProbeBW cycles **[source]**, with `gmtp_cc_minmax_*`.
3. **`BBR.min_rtt`:** windowed minimum of RTT samples over `MinRTTFilterLen = 10 s` **[source]**. RTT samples are corrected by the receiver hold time `elapsed_us` (Section 8.2.1).
4. **Loss rate per round:** `lost_pkts / (recv_pkts + lost_pkts)` per round trip of feedback; `LossThresh = 2 %` **[source]**.
5. **ECN:** when negotiated, `ce_pkts / recv_pkts` per round is treated as a congestion signal with the same threshold; the draft's ECN handling is followed where it specifies it, and is otherwise an open question (Section 14).

#### 5.4.2 State machine (rate domain)

| State | Pacing gain (Q16) | Exit condition | Source |
| --- | --- | --- | --- |
| Startup | `StartupPacingGain = 2.77` (181535) | Full bandwidth reached: `max_bw` grew by less than 25 % (`1.25`) for 3 consecutive rounds; or the high-loss exit of item 2 | [BBR-DRAFT]; item 2 is a **[GMTP choice]** adaptation |
| Drain | `DrainPacingGain = 0.5` (32768) | Estimated queue drained (in-flight estimate at or below the BDP) | [BBR-DRAFT] |
| ProbeBW_DOWN | 0.90 (58982) | Queue drained and headroom reached | [BBR-DRAFT] |
| ProbeBW_CRUISE | 1.0 | Probe wait elapsed: `bw_probe_wait = 2 + random(0..1)` s (or the Reno-coexistence bound of the draft); the random term comes from the per-leg generator of Section 6.3 rule 6 | [BBR-DRAFT] |
| ProbeBW_REFILL | 1.0 | One round | [BBR-DRAFT] |
| ProbeBW_UP | 1.25 (81920) | Loss or inflight above the bound, or the probe filled the pipe | [BBR-DRAFT] |
| ProbeRTT | pacing gain 1.0; the draft's `cwnd_gain = ProbeRTTCwndGain = 0.5` is applied as a rate cap of `0.5 * max_bw` (item 3) | `ProbeRTTDuration = 200 ms` **[source]** and one round | [BBR-DRAFT] `EnterProbeRTT()`; the rate cap is a **[GMTP choice]**; item 5.4.3 |

1. **Pacing rate:** `pacing_gain * max_bw * (100 - PacingMarginPercent) / 100` with `PacingMarginPercent = 1` **[source]**, computed as `gmtp_cc_mul_q16(gmtp_cc_mul_q16(max_bw, pacing_gain), 64881)`.
2. **Startup high-loss exit.** The draft (Section 5.3.1.3) exits Startup on loss when the connection has been in fast recovery for at least one full round, the loss rate over that round exceeds `LossThresh` (2 %) and there were at least `StartupFullLossCnt = 6` loss events in that round. GMTP has no fast recovery; CCID-3 exits when, over one full round of feedback, the loss rate exceeds 2 % and `lost_pkts >= 6` **[GMTP choice]**, which keeps the draft's two thresholds and replaces the recovery condition by "losses were reported for a whole round".
3. **ProbeRTT.** The draft keeps pacing gain 1 and limits the congestion window to `0.5 * BDP` (`EnterProbeRTT()`: `pacing_gain = 1`, `cwnd_gain = ProbeRTTCwndGain`). GMTP cannot enforce a window, so the in-flight limit is approximated by capping the rate at `0.5 * max_bw` for the ProbeRTT duration, which drains the same amount of queue in one `min_rtt` **[GMTP choice]**.
4. **Loss response:** on a round whose loss rate exceeds `LossThresh`, the in-flight bound is reduced by `Beta = 0.7` **[source]** and cruising keeps `Headroom = 0.15` **[source]** below it, as the draft's `inflight_longterm` / `inflight_shortterm` bounds; in the rate domain the bound becomes a rate cap `bound_bytes / min_rtt`.
5. **Advertised rate:** a relay running CCID-3 on its downstream leg advertises upstream `transm_r = min(bound rate, max_bw)`, not the probing pacing rate, so that a probe on one leg does not ripple up the tree.
6. **Floor:** the leg floor `rate_min` of Section 9.4 applies to the pacing rate in every state, including Drain and ProbeRTT.

#### 5.4.3 Probing on a multicast tree

1. **Synchronised probing.** On the multicast leg all reporters share the same data, so ProbeBW_UP probes for all of them at once; the leg's `max_bw` is the minimum over confirmed, non-excluded reporter slots of their windowed maxima (Section 9.2).
2. **Relay chains.** A relay MUST NOT start ProbeBW_UP on its downstream leg while its upstream leg is application-limited by its own advertised rate; it then probes only within the rate it already receives (the media rate is the ceiling). This keeps probes local to the bottleneck leg **[GMTP choice]**.
3. **ProbeRTT mode.** Parameter `probe_rtt`: `0 = draft` (enter ProbeRTT when `min_rtt` was not refreshed for `MinRTTFilterLen`, as specified, with the cap of item 5.4.2.3) or `1 = passive` (no rate reduction; `min_rtt` is refreshed from the RTT samples of all reporters and from idle periods of the media) **[GMTP choice]**. Passive mode avoids a 200 ms dip in a live stream for all receivers of a group; it departs from the draft and the metrics MUST report it. Default: `0` (draft), until the benchmark of Section 11 shows the cost.

#### 5.4.4 In-flight bound

GMTP does not acknowledge every packet, so in-flight data is estimated as `sent_bytes - (recv_rate * interval)` between feedbacks, reset at each feedback. The estimate is used only for the Drain exit and the ProbeBW_UP exit; when no estimate is available the rate rules apply alone.

#### 5.4.5 Parameters

`bbr_startup_gain_q16` (181535), `bbr_loss_thresh_ppm` (20000), `bbr_beta_q16` (45875), `bbr_headroom_q16` (9830, i.e. 0.15), `probe_rtt` (0). All five are fields of `struct gmtp_cc_params` and `struct gmtp_cc_params_user` (Sections 6.2 and 7.1.1).

### 5.5 CCID-4: `lowlat` (delay-based, L4S-capable)

**Sources.** NADA [RFC8698] for the rate law; the loss-based controller of GCC [GCC-DRAFT] as a safety bound; the L4S response of SCReAMv2 [SCREAMV2-DRAFT] and DCTCP [RFC8257] on ECT(1) [RFC9331]; base delay as LEDBAT [RFC6817]. CCID-4 is a composite designed for GMTP. Each element follows its source; the composition is a **[GMTP choice]** to be validated by Section 11.

**Applicability.** `ecn = 0` (delay and loss only) and `ecn = 1` (classic ECN) are the normal modes. `ecn = 2` (L4S) is **experimental and off by default**: it is allowed only when the relay or socket configuration explicitly enables it (`cc.ecn = l4s`, Section 7.3), the local transport has `GMTP_HAL_TP_CAP_ECN`, and the classic-bottleneck detection of item 5.5.4 runs on the live traffic, as [RFC9331] Section 4.3 requires for uncontrolled environments.

#### 5.5.1 RX half

1. **Queueing delay** `d_queue` as Section 4.4, filtered with a minimum over `DFILT = 120 ms` **[source: RFC8698]**.
2. **Loss ratio** `p_loss` and **marking ratio** `p_mark` (CE among ECT packets) over the observation window `LOGWIN = 500 ms` **[source]**.
3. **Ramp-up mode** `rmode = 0` when there was no loss within `LOGWIN` and `d_queue < QEPS = 10 ms` **[source]** for every sample within `LOGWIN`; otherwise `rmode = 1` ([RFC8698] Section 4.2).
4. **Aggregate congestion signal** ([RFC8698] Equations 1 and 2): `d_tilde = d_queue` if `d_queue < QTH`, else `QTH * exp(-LAMBDA * (d_queue - QTH) / QTH)`, applied only while the last loss is within `loss_exp = MULTILOSS * loss_int` packets; then `x_curr = d_tilde + DMARK * (p_mark / PMRREF)^2 + DLOSS * (p_loss / PLRREF)^2`. Constants **[source]**: `QTH = 50 ms`, `LAMBDA = 0.5`, `MULTILOSS = 7.0`, `DMARK = 2 ms`, `PMRREF = 0.01`, `DLOSS = 10 ms`, `PLRREF = 0.01`. The exponential uses `gmtp_cc_exp_neg_q16()`; ratios are in ppm and squared in 64-bit.
5. **ECN codepoints.** With `ecn = 1` (classic) the sender marks ECT(0) and every CE is counted as loss in `p_loss`, the response of [RFC3168]. Only with `ecn = 2` does the sender mark ECT(1) and a CE count as an L4S mark (item 5.5.3).
6. **Feedback interval:** `min(RTT, DELTA)` with `DELTA = 100 ms` **[source]**, so at least once per RTT. In L4S mode the interval is `max(10 ms, min(RTT, DELTA))` **[GMTP choice]**: a floor of 10 ms, to limit feedback overhead on short paths. This is not the SCReAMv2 rule. In [SCREAMV2-DRAFT] `l4s_alpha` is updated when `now - last_update >= min(0.01, s_rtt)` (the draft's comment, "updated at least every 10 ms"): `min(0.01, s_rtt)` is an *upper* bound on the update interval, so on an RTT below 10 ms SCReAMv2 updates every RTT, which is the opposite of a 10 ms floor. With GMTP's interval, `alpha` (Section 5.5.3 item 2, `g = 1/16`) is updated once per feedback: on a 200 ms RTT path that is every 100 ms (twice per RTT, so `alpha` converges faster than a per-RTT update), and on a 5 ms path every 10 ms (once per two RTTs). The FEEDBACK element (Section 8.2.1) carries `qdelay_us = x_curr` with flag `NADA_X`, the raw filtered `d_queue` in `qdelay_raw_us` (which the detector of item 5.5.4 needs), `owd_trend`, `ce_pkts`, `loss_event_rate_ppm`, `recv_rate`, `elapsed_us`, and `rmode` in the flags.

#### 5.5.2 TX half: NADA rate law ([RFC8698] Section 4.3)

1. Initial `r_ref = RMIN`.
2. **Accelerated ramp-up** (`rmode = 0`): `gamma = min(GAMMA_MAX, QBOUND / (rtt + DELTA + DFILT))` and `r_ref = max(r_ref, (1 + gamma) * r_recv)` (Equations 3 and 4), with `GAMMA_MAX = 0.5` and `QBOUND = 50 ms` **[source]**.
3. **Gradual update** (`rmode = 1`): `x_offset = x_curr - PRIO * XREF * RMAX / r_ref`, `x_diff = x_curr - x_prev`, `r_ref = r_ref - KAPPA * (delta / TAU) * (x_offset / TAU) * r_ref - KAPPA * ETA * (x_diff / TAU) * r_ref` (Equations 5 to 7), with `PRIO = 1.0`, `XREF = 10 ms`, `KAPPA = 0.5`, `ETA = 2.0`, `TAU = 500 ms` **[source]** and `delta` the measured feedback interval. Evaluated in signed 64-bit microseconds with `gmtp_cc_smuldiv64()` (Section 4.5).
4. **Clipping** (Equations 8 and 9): `RMIN <= r_ref <= RMAX`. The RFC's defaults are `RMIN = 150 kbps` and `RMAX = 1.5 Mbps` **[source]**. For GMTP **[GMTP choice]**: `RMIN` is the leg floor `rate_min` (default `media_rate / 4`, Section 9.4); `RMAX` is `rate_max` if set, else `max_tx_rate` if non-zero, else `4 * media_rate`. `RMAX` MUST be finite and larger than `RMIN`, because Equation 5 divides by it: `validate_params()` rejects CCID-4 (and negotiation does not offer it) when neither `rate_max`, `max_tx_rate` nor `media_rate` is set (and, like every non-zero CCID, when `rate_min` is 0 and `media_rate` is unset, Section 6.3 rule 7). (`max_tx_rate = 0` means "unlimited" in `libgmtp` and cannot be used as `RMAX`.)
5. The NADA sender-side rate-shaping buffer ([RFC8698] Section 5.2.1) is not used; GMTP's send queue and pacer play that role.

#### 5.5.3 L4S response (`ecn = 2`)

1. The sender marks DATA ECT(1) (`GMTP_HAL_TX_F_ECN`, Section 6.8).
2. Per RTT, `alpha = (1 - g) * alpha + g * F` with `F = ce_pkts / recv_pkts` and `g = 1/16` **[source: RFC8257, SCREAMV2-DRAFT]**.
3. On any CE in an RTT: `r_ref = r_ref * (1 - alpha / 2)`, at most once per RTT (the DCTCP decrease of [RFC8257] Section 3.3 and the SCReAMv2 L4S backoff `l4s_alpha / 2`).
4. While L4S marks are being received the delay term uses `XREF` as is; the NADA marking penalty of item 5.5.1.4 is disabled (`DMARK = 0`) so that a mark is not counted twice **[GMTP choice]**.
5. **Loss response (RFC 9331 Section 4.3 item 2).** A Scalable control "MUST react to packet loss in a way that will coexist safely with Classic congestion controls such as standard Reno". In L4S mode, on a feedback that reports a new loss event, `r_ref = r_ref * BETA_LOSS` with `BETA_LOSS = 0.7` (the SCReAMv2 value, `ref_wnd = ref_wnd * BETA_LOSS`), at most once per RTT, in addition to the loss bound of item 5.5.5.

#### 5.5.4 Classic ECN bottleneck detection (`ecn = 2`, RFC 9331 Section 4.3 item 3)

[RFC9331] Section 4.3 item 3 requires, in uncontrolled environments, monitoring for an ECN-capable AQM that does not support L4S and a detection function that is "implemented and used" and "SHOULD be capable of making the congestion control adapt its ECN-marking response in real time". CCID-4 implements both on live traffic **[GMTP choice]**:

1. **Monitoring.** The TX half keeps, over a sliding window of 2 s, the raw filtered queueing delay `d_queue` reported with each L4S-mode feedback (item 5.5.1.6) and whether that feedback reported CE marks.
2. **Detection.** An L4S AQM marks ECT(1) packets at a very shallow queue: in the tests reported for the DualQ Coupled AQM, the L4S queue kept the average queueing delay below 1 ms and the 99th percentile no worse than 2 ms ([RFC9332] Section 1.4), its example algorithm starts marking L4S packets at `minTh = 800 us` (Appendix A), and its Classic queue targets 15 ms. A classic ECN AQM in a shared queue marks only around its own delay target. CCID-4 therefore declares a classic ECN bottleneck when, within the window, at least 80 % of the feedbacks that report CE also report `d_queue >= QDET`, with `QDET = 5 ms`, and there were at least 8 such feedbacks. 5 ms is more than twice the 99th-percentile L4S delay reported in RFC 9332 and well above the 1 ms resolution of GMTP timestamps (Section 4.3).
3. **Action.** On detection, CCID-4 switches its CE response to the classic one for the rest of the connection: each CE counts as a loss event and is answered with `r_ref = r_ref * BETA_LOSS` (0.7) at most once per RTT, and the `alpha / 2` response of item 5.5.3.3 is no longer used. Following the note in [RFC9331] Section 4.3, it keeps marking ECT(1) while it adapts. The event is exported as the metric `gmtp_cc_l4s_classic_detected` and logged.
4. **Limits.** The detector can miss a classic AQM whose target is below `QDET` and can misfire on a heavily loaded L4S queue; the benchmark L4S cell of Section 11.3 includes a classic-ECN bottleneck (FQ-CoDel or PIE with ECN) to measure both. Section 14 keeps this open.

#### 5.5.5 Loss bound (GCC loss-based controller, [GCC-DRAFT] Section 6)

The TX half keeps `A_s`, updated every feedback with the loss fraction `p` ([GCC-DRAFT] Section 6): `p > 0.10`: `A_s = A_s * (1 - 0.5 * p)`; `0.02 <= p <= 0.10`: unchanged; `p < 0.02`: `A_s = 1.05 * A_s`. The allowed rate is `min(r_ref, A_s)`. This bounds CCID-4 when competing loss-based flows keep the queue full and the delay warping of item 5.5.1.4 has discounted the delay signal. The draft gives neither an initial value nor an upper limit; CCID-4 starts with `A_s = RMAX` and clips it after every update to `[RMIN, min(RMAX, 1.5 * r_recv)]` **[GMTP choice]**, borrowing the `1.5 * R_hat` limit that the draft applies to its delay-based estimate (`A_hat(i) < 1.5 * R_hat(i)`, [GCC-DRAFT] Section 5.5), so that `A_s` cannot grow without bound during long loss-free periods.

#### 5.5.6 Multicast leg

Reporters compute `x_curr`; the relay takes, per Section 9.2, the confirmed, non-excluded reporter with the largest `x_curr` (equivalently the smallest equilibrium rate) as the controlling receiver and applies item 5.5.2 to its samples; `r_recv` is that reporter's receive rate. The loss bound uses the maximum `p` over those reporters. The classic-bottleneck detection of item 5.5.4 runs per reporter slot, and a detection on any slot switches the leg.

#### 5.5.7 Parameters

`nada_xref_us` (10000), `nada_qth_us` (50000), `rate_min` (0 = `media_rate / 4`), `rate_max` (0 = `max_tx_rate` if non-zero, else `4 * media_rate`), `ecn` (0 = off, 1 = classic, 2 = L4S, experimental), `fb_interval_ms` (0 = `min(RTT, 100 ms)`).

## 6. Portable `core/` interface: `gmtp_cc_ops` and the CCID registry

### 6.1 Files

| Path | Content |
| --- | --- |
| `core/include/gmtp/cc.h` | The public framework API of this section. The current declarations (`struct gmtp_mcc`, `struct gmtp_ucc`, `gmtp_mcc_*`, `gmtp_ucc_update()`) move to `core/include/gmtp/cc_legacy.h`, which `cc.h` includes so that existing callers still compile |
| `core/cc/cc.c` | Registry, per-leg dispatch, framework timer, metrics |
| `core/cc/cc_math.c` | Helpers of Section 4.5 |
| `core/cc/cc_wire.c` | Parsing and building of the elements of Section 8 (bounds-checked, no allocation) |
| `core/cc/ccid0/` .. `core/cc/ccid4/` | One directory per CCID; `ccid0/` wraps `core/cc/mcc` and `core/cc/ucc` |
| `tests/core/cc/` | Unit tests and golden traces (Section 11.1) |

All files follow ADR-0001 R1 to R9 and pass `tests/ci/check-core-hygiene.sh` (or its successor).

### 6.2 Data types

```c
/* core/include/gmtp/cc.h (normative shape; field order may change before 1.0) */
#define GMTP_CC_OPS_VERSION 1
#define GMTP_CCID_LEGACY  0
#define GMTP_CCID_TFRC_SP 1
#define GMTP_CCID_CUBIC   2
#define GMTP_CCID_BBR     3
#define GMTP_CCID_LOWLAT  4
#define GMTP_CCID_EXP_MIN 128
#define GMTP_CCID_EXP_MAX 254
#define GMTP_CCID_NONE    255
#define GMTP_CC_MAX_REPORTERS 8   /* reporter slots per multicast leg, Section 9 */
#define GMTP_CC_MAX_PREF      8   /* CCIDs in an OFFER, Section 8.2 */

enum gmtp_cc_role { GMTP_CC_ROLE_TX = 0, GMTP_CC_ROLE_RX = 1 };
enum gmtp_cc_leg  { GMTP_CC_LEG_UNICAST = 0, GMTP_CC_LEG_MCAST = 1 };

/* Feedback-sample flags. Bits 0..6 are also the wire flags of Section 8.2.1. */
#define GMTP_CC_FB_NEW_LOSS     (1u << 0)
#define GMTP_CC_FB_APP_LIMITED  (1u << 1)
#define GMTP_CC_FB_ECN_VALID    (1u << 2)
#define GMTP_CC_FB_DELAY_VALID  (1u << 3)
#define GMTP_CC_FB_RMODE        (1u << 4)  /* CCID-4: gradual mode */
#define GMTP_CC_FB_NADA_X       (1u << 5)  /* CCID-4: qdelay_us carries x_curr */
#define GMTP_CC_FB_ELAPSED_VALID (1u << 6) /* elapsed_us is valid */
#define GMTP_CC_FB_LEGACY       (1u << 15) /* internal: only legacy_rate is valid */

struct gmtp_cc_fb {                 /* one feedback sample, Section 4.2 */
	uint64_t recv_rate;            /* B/s */
	uint32_t interval_us;
	uint32_t rtt_us;               /* filled by the TX half, hold time removed */
	uint32_t elapsed_us;           /* receiver hold time (RFC 5348 t_delay) */
	uint32_t loss_event_rate_ppm;
	uint32_t recv_pkts, lost_pkts, ce_pkts;
	uint32_t qdelay_us;            /* or NADA x_curr */
	uint32_t qdelay_raw_us;        /* filtered d_queue (CCID-4) */
	int32_t  owd_trend;            /* us per s */
	uint32_t legacy_rate;          /* transm_r of the carrying packet */
	uint16_t flags;                /* GMTP_CC_FB_* */
	uint8_t  ccid;
	uint8_t  reporter;             /* slot index on a multicast leg */
};

/* Parameter mask bits (gmtp_cc_params.mask, gmtp_cc_params_user.mask). */
#define GMTP_CC_P_FB_INTERVAL   (1u << 0)
#define GMTP_CC_P_MIN_INTERVAL  (1u << 1)
#define GMTP_CC_P_S_NOMINAL     (1u << 2)
#define GMTP_CC_P_HEADER_H      (1u << 3)
#define GMTP_CC_P_T_MBI         (1u << 4)
#define GMTP_CC_P_CUBIC_C       (1u << 5)
#define GMTP_CC_P_CUBIC_BETA    (1u << 6)
#define GMTP_CC_P_BBR_STARTUP   (1u << 7)
#define GMTP_CC_P_BBR_LOSS      (1u << 8)
#define GMTP_CC_P_BBR_BETA      (1u << 9)
#define GMTP_CC_P_BBR_HEADROOM  (1u << 10)
#define GMTP_CC_P_NADA_XREF     (1u << 11)
#define GMTP_CC_P_NADA_QTH      (1u << 12)
#define GMTP_CC_P_RATE_MIN      (1u << 13)
#define GMTP_CC_P_RATE_MAX      (1u << 14)
#define GMTP_CC_P_ECN           (1u << 15)
#define GMTP_CC_P_UCC_MODE      (1u << 16)
#define GMTP_CC_P_PROBE_RTT     (1u << 17)
#define GMTP_CC_P_FLAGS         (1u << 18)  /* the GMTP_CC_F_* bits below */
#define GMTP_CC_P_ALL           ((1u << 19) - 1)

/* Boolean options (gmtp_cc_params.flags, gmtp_cc_params_user.flags). */
#define GMTP_CC_F_FAST_CONV     (1u << 0)   /* CCID-2, default on */
#define GMTP_CC_F_HYSTART       (1u << 1)   /* CCID-2, default on */
#define GMTP_CC_PREF_STRICT     (1u << 31)  /* Section 7.1.4; socket level only */

struct gmtp_cc_params {             /* validated by ops->validate_params */
	uint32_t mask;                 /* GMTP_CC_P_*: which fields below are set */
	uint32_t flags;                /* GMTP_CC_F_* */
	uint32_t fb_interval_ms;
	uint32_t min_interval_us;      /* CCID-1 */
	uint32_t s_nominal;            /* CCID-1 */
	uint32_t header_h;             /* CCID-1, 0 = per encapsulation */
	uint32_t t_mbi_s;              /* CCID-1 */
	uint32_t cubic_c_q10;          /* CCID-2 */
	uint32_t cubic_beta_q16;       /* CCID-2 */
	uint32_t bbr_startup_gain_q16; /* CCID-3 */
	uint32_t bbr_loss_thresh_ppm;  /* CCID-3 */
	uint32_t bbr_beta_q16;         /* CCID-3 */
	uint32_t bbr_headroom_q16;     /* CCID-3 */
	uint32_t nada_xref_us;         /* CCID-4 */
	uint32_t nada_qth_us;          /* CCID-4 */
	uint32_t reserved0;            /* keeps the 64-bit fields 8-aligned */
	uint64_t rate_min, rate_max;   /* B/s; 0 = derived from the flow (Section 9.4) */
	uint8_t  ecn;                  /* 0 off, 1 classic, 2 L4S (experimental) */
	uint8_t  ucc_mode;             /* CCID-0: 0 static, 1 rcp */
	uint8_t  probe_rtt;            /* CCID-3: 0 draft, 1 passive */
	uint8_t  reserved[5];
};

struct gmtp_cc_metrics {            /* Section 6.7 */
	uint64_t allowed_rate, pacing_rate, recv_rate;
	uint32_t srtt_us, min_rtt_us, qdelay_us, loss_ppm;
	uint32_t ce_ppm, n_feedback, n_nofeedback, n_cong_events;
	uint32_t n_floor_excluded;     /* reporter slots excluded by the floor rule */
	uint8_t  ccid, state, limiting_reporter;
	uint8_t  flags;                /* bit 0 L4S classic bottleneck detected,
	                                  bit 1 passive ProbeRTT, bit 2 TFRC-SP min interval on */
};

struct gmtp_cc_ctx {                /* passed to every callback */
	const struct gmtp_cc_ops *ops;
	const struct gmtp_cc_params *params;
	void *priv;                    /* ops->priv sizes, owned by the leg */
	uint64_t rng;                  /* per-leg generator state, Section 6.3 rule 6 */
	uint64_t media_rate, max_tx_rate; /* B/s, from the flow; 0 = unset (Section 9.4) */
	uint64_t start_rate;           /* B/s; seed at confirmation, Section 8.5 item 4; 0 = cold start */
	uint32_t start_srtt_us;         /* 0 = unknown */
	uint16_t mss;
	uint8_t  leg, role;            /* enum gmtp_cc_leg, enum gmtp_cc_role */
	uint8_t  n_reporters;
};
```

### 6.3 `struct gmtp_cc_ops`

```c
#define GMTP_CC_OPS_F_NEEDS_ECN    (1u << 0) /* cannot run without TP_CAP_ECN (L4S mode) */
#define GMTP_CC_OPS_F_NEEDS_OWD    (1u << 1) /* uses one-way delay (CCID-4) */
#define GMTP_CC_OPS_F_MCAST_OK     (1u << 2) /* may run on a multicast leg */
#define GMTP_CC_OPS_F_EXPERIMENTAL (1u << 3) /* CCID 128..254 */

struct gmtp_cc_ops {
	uint16_t version;          /* GMTP_CC_OPS_VERSION */
	uint16_t size;             /* sizeof(struct gmtp_cc_ops) */
	uint8_t  ccid;
	uint8_t  flags;            /* GMTP_CC_OPS_F_* */
	const char *name;          /* "legacy", "tfrc-sp", "cubic", "bbr", "lowlat" */
	uint32_t tx_priv_size;     /* <= 256 */
	uint32_t rep_priv_size;    /* per reporter slot, <= 128 */
	uint32_t rx_priv_size;     /* <= 768 */

	int  (*validate_params)(const struct gmtp_cc_params *p,
				uint64_t media_rate, uint64_t max_tx_rate);
	                           /* GMTP_OK / GMTP_EINVAL */
	/* TX half */
	void (*tx_init)(struct gmtp_cc_ctx *c, uint64_t now_ns);
	void (*rep_init)(struct gmtp_cc_ctx *c, unsigned slot, uint64_t now_ns);
	void (*on_feedback)(struct gmtp_cc_ctx *c, const struct gmtp_cc_fb *fb,
			    uint64_t now_ns);
	void (*on_nofeedback)(struct gmtp_cc_ctx *c, uint64_t now_ns);
	void (*on_sent)(struct gmtp_cc_ctx *c, uint32_t bytes, bool app_limited,
			uint64_t now_ns);                       /* optional */
	uint64_t (*rep_rate)(const struct gmtp_cc_ctx *c);   /* rate to advertise upstream */
	uint64_t (*pacing_rate)(const struct gmtp_cc_ctx *c);
	uint64_t (*next_timer_ns)(const struct gmtp_cc_ctx *c, uint64_t now_ns);

	/* RX half */
	void (*rx_init)(struct gmtp_cc_ctx *c, uint64_t now_ns);
	void (*on_data)(struct gmtp_cc_ctx *c, uint32_t seq, uint32_t tstamp_ms,
			uint32_t bytes, uint8_t ecn, uint64_t now_ns);
	bool (*fb_due)(const struct gmtp_cc_ctx *c, uint64_t now_ns);
	void (*build_fb)(struct gmtp_cc_ctx *c, struct gmtp_cc_fb *out, uint64_t now_ns);
	uint32_t (*legacy_rate)(const struct gmtp_cc_ctx *c);  /* Section 8.2.2 */

	void (*get_metrics)(const struct gmtp_cc_ctx *c, struct gmtp_cc_metrics *m);
};
```

Rules:

1. **Atomic context.** Every callback runs in the caller's context (softirq in the Linux kernel, the event loop in `libgmtp`) with the flow lock held; it MUST NOT sleep, allocate or call the HAL except `gmtp_hal_div64_u64()` (through `gmtp_cc_div64()`). Time comes in as `now_ns`; callbacks do not read clocks. Randomness comes only from `gmtp_cc_rand32()` (rule 6).
2. **One timer per leg.** The framework owns one `gmtp_hal_timer_t` per leg, armed at `next_timer_ns()`; when it fires the framework calls `on_nofeedback()` (TX) or `fb_due()`/`build_fb()` (RX). CCIDs never own timers.
3. **Private state.** The framework provides `tx_priv_size + n_reporters * rep_priv_size` (TX) or `rx_priv_size` (RX) bytes, zeroed, in memory allocated when the flow is created (not on the per-packet path). Size bounds are checked at registration.
4. **Mandatory callbacks.** `validate_params`, `tx_init`, `on_feedback`, `on_nofeedback`, `rep_rate`, `pacing_rate`, `next_timer_ns`, `rx_init`, `on_data`, `fb_due`, `build_fb`, `legacy_rate`, `get_metrics`. `rep_init` and `on_sent` are optional (NULL).
5. **Determinism.** Given the same sequence of calls, `now_ns` values and generator seed, a CCID produces the same outputs on every port and in the kernel; the unit tests replay recorded call sequences with a fixed seed.
6. **Randomness.** When it creates a leg, the framework fills `ctx->rng` with `gmtp_hal_random_bytes()` (`hal/include/gmtp_hal.h:366-368`; it cannot fail), forcing a non-zero value. `uint32_t gmtp_cc_rand32(struct gmtp_cc_ctx *c)` advances it with xorshift64* (shifts 12, 25, 27, multiplier `0x2545F4914F6CDD1D`, upper 32 bits returned): no division, no HAL call, so it is allowed in callbacks. CCID-3 draws the `random(0..1)` s term of `bw_probe_wait` as `gmtp_cc_rand32(c) % 1001` ms, a 32-bit `%` (ADR-0001 Section 5.2 item 3 forbids only 64-bit `/` and `%`). Test harnesses set `ctx->rng` explicitly. The OFFER nonce of Section 8.2 is *not* drawn from this generator: the framework (or `gmtp_cc_leg_build_offer()`, which is not a callback and may call the HAL) fills it from `gmtp_hal_random_bytes()` (Section 8.5 item 1).
7. **`validate_params` and the media rate.** `validate_params()` (and negotiation, which must not offer a CCID that would be rejected) rejects a non-zero CCID when `rate_min` is 0 and `media_rate` is unset (0), because CCIDs 1 to 4 require a non-zero floor (Section 9.4) and CCID-4 also requires a finite `RMAX` (Section 5.5.2 item 4).

### 6.4 Registry

ADR-0001 R9 forbids writable static data, so the registry has two parts:

1. A `const` table of built-in CCIDs: `static const struct gmtp_cc_ops *const gmtp_cc_builtin[] = { &gmtp_ccid0_ops, ..., &gmtp_ccid4_ops };`.
2. A per-`struct gmtp_core` table of up to 16 additional entries, for experimental CCIDs (128..254), plus a 256-bit `cc_allowed` mask and a `cc_default` CCID taken from `struct gmtp_core_cfg`.

```c
int gmtp_cc_register(struct gmtp_core *core, const struct gmtp_cc_ops *ops);
	/* GMTP_EINVAL bad version/size/sizes or ccid not 128..254;
	   GMTP_EEXIST already registered; GMTP_ENOMEM table full */
int gmtp_cc_unregister(struct gmtp_core *core, uint8_t ccid);  /* GMTP_EBUSY if in use */
const struct gmtp_cc_ops *gmtp_cc_find(const struct gmtp_core *core, uint8_t ccid);
bool gmtp_cc_allowed(const struct gmtp_core *core, uint8_t ccid);
int  gmtp_cc_set_allowed(struct gmtp_core *core, const uint8_t *ccids, unsigned n);
```

A CCID that is registered but not allowed cannot be selected or offered. Unregistering a CCID that is in use by any flow fails with `GMTP_EBUSY` (the Linux adapter keeps a module reference per flow).

### 6.5 Per-leg API used by the protocol code

```c
int  gmtp_cc_leg_init(struct gmtp_cc_leg_state *l, struct gmtp_core *core,
		      uint8_t ccid, const struct gmtp_cc_params *p,
		      uint8_t leg, uint8_t role, uint64_t now_ns);
void gmtp_cc_leg_destroy(struct gmtp_cc_leg_state *l);
void gmtp_cc_leg_feedback(struct gmtp_cc_leg_state *l, const struct gmtp_cc_fb *fb,
			  uint64_t now_ns);
void gmtp_cc_leg_sent(struct gmtp_cc_leg_state *l, uint32_t bytes, bool app_limited,
		      uint64_t now_ns);
void gmtp_cc_leg_data(struct gmtp_cc_leg_state *l, uint32_t seq, uint32_t tstamp_ms,
		      uint32_t bytes, uint8_t ecn, uint64_t now_ns);
uint64_t gmtp_cc_leg_rate(const struct gmtp_cc_leg_state *l);     /* allowed */
uint64_t gmtp_cc_leg_pacing(const struct gmtp_cc_leg_state *l);
uint32_t gmtp_cc_leg_transm_r(const struct gmtp_cc_leg_state *l); /* saturated u32 */
int  gmtp_cc_leg_reporter_add(struct gmtp_cc_leg_state *l, const struct gmtp_hal_addr *a,
			      bool offered, uint8_t nclients);    /* slot, or GMTP_ENOMEM when not
							      among the 8 most representative (Section 9.1) */
/* Negotiation (Section 8): build an OFFER, answer one with a SELECT, check a SELECT. */
int  gmtp_cc_leg_build_offer(struct gmtp_cc_leg_state *l, uint8_t *buf, size_t len);
int  gmtp_cc_leg_on_offer(struct gmtp_cc_leg_state *l, const uint8_t *el, size_t len,
			  const uint8_t self_id[16], uint8_t *sel, size_t sel_len);
int  gmtp_cc_leg_on_select(struct gmtp_cc_leg_state *l, const uint8_t *el, size_t len,
			   const uint8_t expected_id[16]);
void gmtp_cc_leg_reporter_del(struct gmtp_cc_leg_state *l, unsigned slot);
```

`struct gmtp_cc_leg_state` is embedded in the flow (`struct gmtp_flow` of `core/`, or `gmtp_sock` / relay entry in the kernel adapter until #71). The protocol code calls the leg API at the points listed in issue A (Section 13): DATA reception, FEEDBACK/ACK reception, transmission, the relay's MCC timer, the build of ACK, FEEDBACK and REGISTER (legacy `transm_r`, Section 8.2.2), and the CC packet (Section 8.3).

### 6.6 CCID-0 adapter

`ccid0/` is a thin adapter: its TX and RX halves call the existing legacy code paths and reproduce Section 2 bit for bit, including the 32-bit arithmetic. In the kernel, until #71 lands, CCID-0 keeps running the existing `gmtp/common/net/gmtp/mcc` and `gmtp-inter` code and the framework only selects whether a flow uses it or a core CCID.

### 6.7 Metrics

Every leg exports `struct gmtp_cc_metrics`. `relayd` (#65) exposes them as Prometheus metrics with labels `flow`, `ccid`, `leg` (`up`, `down`) and `role`: `gmtp_cc_allowed_rate_bytes`, `gmtp_cc_pacing_rate_bytes`, `gmtp_cc_recv_rate_bytes`, `gmtp_cc_srtt_seconds`, `gmtp_cc_min_rtt_seconds`, `gmtp_cc_qdelay_seconds`, `gmtp_cc_loss_ratio`, `gmtp_cc_ce_ratio`, `gmtp_cc_feedback_total`, `gmtp_cc_nofeedback_total`, `gmtp_cc_congestion_events_total`, `gmtp_cc_floor_excluded_total` (Section 9.4), `gmtp_cc_l4s_classic_detected` (Section 5.5.4), `gmtp_cc_state` and `gmtp_cc_limiting_reporter`. Negotiation and parsing events (ignored SELECT, failed confirmation, malformed container, under-rate queue drops) are counted as `gmtp_cc_events_total` with a `reason` label. The Linux adapter returns the same values through `GMTP_SOCKOPT_CC_INFO` as `struct gmtp_cc_info` (Section 7.1.1).

### 6.8 HAL 0.3 request: ECN metadata

HAL contract 0.2 has no ECN field. CCID-2 (classic ECN), CCID-3 (optional) and CCID-4 (L4S) need it. This document requests a minor revision, 0.3, compatible with 0.2 (new fields take the `reserved` space, new flag and capability bits):

1. `struct gmtp_hal_rx_meta`: `uint8_t ecn` (the two ECN bits of the received IP header, 0 when unknown), taking one byte of the existing `uint16_t reserved`.
2. `struct gmtp_hal_tx_meta`: `uint8_t ecn` in its `reserved` space, used only when the new flag `GMTP_HAL_TX_F_ECN` (`1u << 4`) is set.
3. Capability `GMTP_HAL_TP_CAP_ECN` (`1u << 7`): the transport can both read and set ECN bits. Over UDP this needs `IP_RECVTOS`/`IPV6_RECVTCLASS` and `IP_TOS`/`IPV6_TCLASS` (or the platform equivalent).
4. When the capability is absent, the framework negotiates `ecn = 0` (Section 8.5) and CCIDs run their loss-only paths.

The ADR-0001 amendment is part of issue A.

## 7. Selection at socket creation

### 7.1 Linux kernel (`setsockopt`)

#### 7.1.1 New socket options

`enum gmtp_sockopt_codes` in `include/uapi/linux/gmtp.h` (both `linux/patches/*` trees) ends at `GMTP_SOCKOPT_UCC_TYPE` (13). The new options are appended so that existing numbers do not change, and mirrored in `app/include/gmtp.h`:

| Option | Value | `optval` | Get | Set |
| --- | --- | --- | --- | --- |
| `GMTP_SOCKOPT_CCID` | 14 | `int` (one CCID, 0..254) | Before the handshake: the configured first preference. After: the negotiated CCID of the socket's leg | Before `connect()`/`listen()` only. Equivalent to a preference list of one entry |
| `GMTP_SOCKOPT_CCID_PREF_LIST` | 15 | `uint8_t[1..8]` (CCIDs in preference order); `optlen` is the count | The configured list | Before `connect()`/`listen()` only |
| `GMTP_SOCKOPT_CC_PARAMS` | 16 | `struct gmtp_cc_params_user` | The configured parameters | Before `connect()`/`listen()` only |
| `GMTP_SOCKOPT_CC_INFO` | 17 | `struct gmtp_cc_info` | Live metrics of the socket's leg | Read-only (`-ENOPROTOOPT` on set) |

Both structures have the same layout on every Linux ABI: all `__u32` fields first (a multiple of 8 octets), then 8-aligned `__aligned_u64` fields, then octet fields padded to a multiple of 8. No implicit padding exists, so i386 (where `__u64` is only 4-aligned) and x86-64, arm and arm64 agree.

```c
/* include/uapi/linux/gmtp.h. GMTP_CC_P_*, GMTP_CC_F_* and GMTP_CC_PREF_STRICT
 * have the values of Section 6.2. */
struct gmtp_cc_params_user {        /* 88 octets on every ABI */
	__u32 struct_size;             /*  0: sizeof, for extension */
	__u32 flags;                   /*  4: GMTP_CC_F_*, GMTP_CC_PREF_STRICT */
	__u32 mask;                    /*  8: GMTP_CC_P_*: which fields are set */
	__u32 fb_interval_ms;          /* 12 */
	__u32 min_interval_us;         /* 16 */
	__u32 s_nominal;               /* 20 */
	__u32 header_h;                /* 24 */
	__u32 t_mbi_s;                 /* 28 */
	__u32 cubic_c_q10;             /* 32 */
	__u32 cubic_beta_q16;          /* 36 */
	__u32 bbr_startup_gain_q16;    /* 40 */
	__u32 bbr_loss_thresh_ppm;     /* 44 */
	__u32 bbr_beta_q16;            /* 48 */
	__u32 bbr_headroom_q16;        /* 52 */
	__u32 nada_xref_us;            /* 56 */
	__u32 nada_qth_us;             /* 60 */
	__aligned_u64 rate_min;        /* 64 */
	__aligned_u64 rate_max;        /* 72 */
	__u8  ecn;                     /* 80 */
	__u8  ucc_mode;                /* 81 */
	__u8  probe_rtt;               /* 82 */
	__u8  reserved[5];             /* 83..87, MUST be 0 */
};

struct gmtp_cc_info {               /* 72 octets on every ABI */
	__u32 struct_size;             /*  0 */
	__u8  ccid;                    /*  4: negotiated CCID */
	__u8  ecn;                     /*  5: negotiated ECN mode */
	__u8  state;                   /*  6: CCID-specific state */
	__u8  flags;                   /*  7: gmtp_cc_metrics.flags */
	__aligned_u64 allowed_rate;    /*  8: B/s */
	__aligned_u64 pacing_rate;     /* 16 */
	__aligned_u64 recv_rate;       /* 24 */
	__u32 srtt_us;                 /* 32 */
	__u32 min_rtt_us;              /* 36 */
	__u32 qdelay_us;               /* 40 */
	__u32 loss_ppm;                /* 44 */
	__u32 ce_ppm;                  /* 48 */
	__u32 n_feedback;              /* 52 */
	__u32 n_nofeedback;            /* 56 */
	__u32 n_cong_events;           /* 60 */
	__u32 n_floor_excluded;        /* 64 */
	__u8  limiting_reporter;       /* 68: 0xFF = none */
	__u8  reserved[3];             /* 69..71 */
};
```

The header MUST carry `_Static_assert` checks for both sizes and for the offsets of `rate_min` (64), `ecn` (80) and `allowed_rate` (8), and CI MUST compile them for i686, x86-64, arm and arm64 (issue A). This layout was checked with Clang for `i686-linux-gnu`, `x86_64-linux-gnu`, `armv7a-linux-gnueabihf` and `aarch64-linux-gnu`, and with GCC `-m32` (GMTP-CRO, for this revision). The kernel copies `min(optlen, sizeof)` octets, rejects `struct_size` below 88, and requires any octets it does not know to be zero (`-EINVAL` otherwise), so that later versions can append fields.

#### 7.1.2 When they may be set

1. The options may be set only while the socket is in `GMTP_CLOSED`, that is, before `connect()` (client, or server side of a relay leg) and before `listen()` (server). After that, `setsockopt()` returns `-EISCONN`.
2. `bind()` does not lock the options. A relay or server often binds early and decides the controller later from its configuration; there is no CCID state tied to the local address. **(Deviation from the #47 brief, which lists `bind()`; flagged for review.)**
3. A listening socket's options are inherited by every child socket created by `accept()`; the negotiated CCID of each child can differ (Section 8) and is read with `getsockopt(GMTP_SOCKOPT_CCID)` on the child.

#### 7.1.3 Errors

The same conditions give the same error class in the kernel and in `libgmtp` (Section 7.2):

| Condition | Kernel | `libgmtp` |
| --- | --- | --- |
| Socket not in `GMTP_CLOSED` (connecting, listening or connected) | `-EISCONN` | `GMTP_EINVAL` (`GMTP_EBUSY` means "connection owned by another context", `hal/include/gmtp_hal.h:144`, and is not used for a socket in the wrong state) |
| CCID not registered | `-ENOENT` | `GMTP_ENOENT` |
| CCID registered but not allowed: not in `net.gmtp.cc_allowed` / `cc.allowed`, or experimental (128..254) and the caller lacks `CAP_NET_ADMIN` in the socket's network namespace (kernel only) | `-EPERM` | `GMTP_ENOTSUP` (`libgmtp` has no privilege model and `enum gmtp_err` has no `EPERM`) |
| CCID 255, empty or too long list, duplicate entries, `optlen` or `struct_size` too short, non-zero reserved octets, parameter outside its validated range (`ops->validate_params()`), unknown bits in `mask` or `flags` | `-EINVAL` | `GMTP_EINVAL` |
| `GMTP_SOCKOPT_CC_INFO` set | `-ENOPROTOOPT` | `GMTP_EINVAL` |

#### 7.1.4 Defaults and sysctls

1. `net.gmtp.cc_default` (default `0`): the CCID used when the application sets nothing.
2. `net.gmtp.cc_allowed` (default `"0 1 2 3 4"`): CCIDs that unprivileged sockets may select; CCID-0 is always allowed and cannot be removed. Only `CAP_NET_ADMIN` may write either sysctl.
3. Unless `GMTP_CC_PREF_STRICT` is set, the kernel appends CCID-0 to the end of every preference list that lacks it, so that negotiation with a legacy peer always succeeds (Section 8).
4. With `GMTP_CC_PREF_STRICT`, if negotiation does not end with a confirmed CCID from the list (no accepted SELECT after the native retransmissions of Section 8.5 item 1, or, over GMTP-UDP, no SELECT in the first REQUESTNOTIFY or REGISTER_REPLY; a SELECT with the REJECT flag; or no confirmation), the socket sends RESET with the existing `GMTP_RESET_CODE_MANDATORY_ERROR` and the connection fails with `-EOPNOTSUPP` (reported by `connect()` for blocking sockets, or on the next call for non-blocking ones).

#### 7.1.5 Example

```c
int fd = socket(AF_INET, SOCK_GMTP, IPPROTO_GMTP);
uint8_t pref[] = { GMTP_CCID_LOWLAT, GMTP_CCID_TFRC_SP };   /* CCID-0 appended */
setsockopt(fd, SOL_GMTP, GMTP_SOCKOPT_FLOWNAME, flow, GMTP_FLOWNAME_LEN);
setsockopt(fd, SOL_GMTP, GMTP_SOCKOPT_CCID_PREF_LIST, pref, sizeof(pref));
struct gmtp_cc_params_user p = { .struct_size = sizeof(p), .mask = GMTP_CC_P_ECN,
				 .ecn = 1 };                /* classic ECN */
setsockopt(fd, SOL_GMTP, GMTP_SOCKOPT_CC_PARAMS, &p, sizeof(p));
connect(fd, (struct sockaddr *)&srv, sizeof(srv));
int ccid; socklen_t l = sizeof(ccid);
getsockopt(fd, SOL_GMTP, GMTP_SOCKOPT_CCID, &ccid, &l);    /* 4, 1 or 0 */
```

### 7.2 `libgmtp`

`libgmtp` (#64) was merged with PR #136 on 2 December 2026 (`main` at `67c9ba237`). Its header `lib/libgmtp/include/gmtp/libgmtp.h` exposes `gmtp_socket *gmtp_socket_new(gmtp_loop *loop)` and `int gmtp_setsockopt(gmtp_socket *s, int opt, const void *val, size_t len)` with options `GMTP_SO_FLOWNAME` (1) to `GMTP_SO_UNICAST` (6), and returns negative `enum gmtp_err` values. This document adds a configuration object passed at creation, so that the controller is fixed before the first packet:

```c
typedef struct gmtp_session_config {
	uint32_t struct_size;            /* sizeof(gmtp_session_config_t) */
	uint32_t version;                /* GMTP_SESSION_CONFIG_VERSION = 1 */
	uint8_t  ccid_pref[8];           /* GMTP_CCID_* in preference order */
	uint8_t  n_ccid_pref;            /* 0 = library default (CCID-0) */
	uint8_t  strict;                 /* as GMTP_CC_PREF_STRICT */
	uint8_t  ecn;                    /* 0 off, 1 classic, 2 L4S (experimental, needs TP_CAP_ECN) */
	uint8_t  reserved[5];            /* MUST be 0; keeps the pointer 8-aligned */
	const struct gmtp_cc_params *cc_params; /* NULL = defaults */
	uint64_t media_rate;             /* B/s, 0 = unset */
	uint64_t max_tx_rate;            /* B/s, 0 = unlimited */
} gmtp_session_config_t;

void gmtp_session_config_init(gmtp_session_config_t *cfg);   /* fills defaults */
gmtp_socket *gmtp_socket_new_with_config(gmtp_loop *loop,
					 const gmtp_session_config_t *cfg,
					 int *err);                  /* *err: gmtp_err */
/* Negotiated CCID (0..254) once the handshake and confirmation are done;
 * GMTP_ENOTCONN (-6) before that. Never returns a positive error. */
int gmtp_socket_get_ccid(const gmtp_socket *s);
int gmtp_socket_get_cc_info(const gmtp_socket *s, struct gmtp_cc_metrics *out);
```

1. `gmtp_socket_new(loop)` keeps working and is equivalent to `gmtp_socket_new_with_config(loop, <defaults>, NULL)`.
2. `gmtp_setsockopt()` gains `GMTP_SO_CCID` (7), `GMTP_SO_CCID_PREF_LIST` (8) and `GMTP_SO_CC_PARAMS` (9), right after `GMTP_SO_UNICAST` (6), with the timing rule of Section 7.1.2 and the error mapping of Section 7.1.3.
3. `struct_size` lets later versions add fields; the library rejects a `struct_size` smaller than version 1's and accepts trailing octets it does not know only when they are zero.
4. `gmtp_session_config_t` is an in-process structure of a user-space library, not a kernel ABI: it follows the C compiler's layout for the target (it contains a pointer), and `struct_size` is what keeps it extensible.

### 7.3 `relayd`

`relayd` (#65) reads per-flow or global keys:

| Key | Meaning | Default |
| --- | --- | --- |
| `cc.up.prefer` | Preference list offered on the upstream leg (to the server or upstream relay) | `0` |
| `cc.down.prefer` | Preference list for downstream legs: server priority on unicast legs (Section 8.5); its first allowed multicast-capable entry is the CCID of each new multicast leg (Section 8.6) | `0` |
| `cc.allowed` | CCIDs this relay may run | `0 1 2 3 4` |
| `cc.ecn` | `off`, `classic`, `l4s` (`l4s` is experimental, Section 5.5.3) | `off` |
| `cc.params` | `name=value` list mapped to `gmtp_cc_params` (including `rate_min`, Section 9.4) | empty |

## 8. Handshake negotiation and wire signalling

### 8.1 Principles

1. **Absent means CCID-0.** A node that receives no CC signalling from its neighbour on a leg runs CCID-0 on that leg. Every GMTP v1 node is therefore a valid CCID-0 peer, and no existing packet layout changes.
2. **Per hop.** Negotiation is between the two ends of one leg (Section 4.1). A relay negotiates its upstream leg and each downstream leg separately and never forwards CC elements across legs.
3. **Server priority on unicast legs, relay policy on multicast legs.** As DCCP's CCID feature ([RFC4340] Sections 6.3.1 and 10), the upstream end (the CC sender: server or upstream relay) chooses on a unicast leg: the first CCID in *its own* preference list that also appears in the downstream end's offer and is allowed locally. On a multicast leg the relay fixes one CCID for the whole leg by policy (Section 8.6).
4. **Never in DATA or DATAACK.** The native kernel computes the payload offset of DATA from the type and ignores `hdrlen` (`gmtp_data()`, note N10 of `gmtp-over-udp.md`), so any extension there would corrupt the media of every legacy receiver.
5. **Never in native REQUEST, REQUESTNOTIFY, REGISTER, REGISTER_REPLY or ROUTE_NOTIFY.** Legacy nodes rewrite or reinterpret these packets in place, so an extension there corrupts what they do (GMTP-REV review of PR #137, finding 1; traced in Section 8.3.1). Native negotiation uses a dedicated control packet sent after the existing handshake (Section 8.3); the only CC data in existing native packets is the FEEDBACK element in ACK and FEEDBACK (Section 8.3.4).
6. **Byte order.** All multi-octet fields of the new elements and of the new packet type are in network byte order (big-endian), unlike the little-endian numeric fields of Profile 1 (`gmtp-over-udp.md`, note N1). The fixed header of the new packet type keeps the Profile 1 encoding.

### 8.2 Elements

The same element encoding is carried in the native CC packet and ACK/FEEDBACK extension (Section 8.3) and in the GMTP-UDP option (Section 8.4). Each element is `Kind (1 octet), Len (1 octet, total element length including Kind and Len), Value`, except PAD.

| Kind | Name | Len | Value | Native GMTP | GMTP over UDP |
| --- | --- | --- | --- | --- | --- |
| 0 | PAD | (none, 1 octet) | none; fills to the container's alignment | anywhere (repeatable) | anywhere (repeatable) |
| 1 | OFFER | 8 + N | Flags (1 octet: bit 0 = sender can do ECN, bit 1 = sender allows L4S, bits 7..2 = 0); N (1 octet, 1..8); Nonce (4 octets, non-zero, from `gmtp_hal_random_bytes()`, Section 8.5 item 1); CCID list (N octets, preference order, no duplicates, never 255) | CC packet, downstream to upstream | REQUEST, REGISTER |
| 2 | SELECT | 26 | CCID (1 octet); Flags (1 octet: bit 0 = ECN on, bit 1 = L4S (ECT(1)), bit 2 = REJECT (no CCID of the offer is acceptable; CCID then names the leg's CCID or 0), bits 7..3 = 0); FB interval (2 octets, ms, 0 = once per RTT); Nonce (4 octets, copied from the OFFER); Selector id (16 octets: the selector's `relay_id`; 16 zero octets for a server) | CC packet, upstream to downstream | REQUESTNOTIFY, REGISTER_REPLY |
| 3 | FEEDBACK | 48 | Section 8.2.1 | extension of ACK and FEEDBACK (Section 8.3.4) | ACK, FEEDBACK |
| 4..127 | reserved | | A receiver MUST ignore an unknown element and skip `Len` octets | | |
| 128..255 | experimental | | For experimental CCIDs; ignored when unknown | | |

FEEDBACK is sent only after a SELECT was accepted on that leg (or, on a multicast leg, by a reporter whose RX half was configured by a SELECT, Section 8.6). At most one OFFER and one SELECT per container, and at most one FEEDBACK per packet. A malformed element (Len below its minimum, beyond the container, N outside 1..8, duplicate CCIDs, nonce 0, unknown flag bits set) makes the receiver ignore the whole container (not the packet) and count the event in a metric. SELECT is never carried in ROUTE_NOTIFY: ROUTE_NOTIFY travels from downstream to upstream (its ports are swapped and it is sent towards the server: `gmtp-inter/build.c:40-77`, `input-inter.c:470`, `output.c:309-331`), so it cannot carry the upstream end's answer.

#### 8.2.1 FEEDBACK element

| Offset | Size | Field | Meaning (Section 4.2) |
| --- | --- | --- | --- |
| 0 | 1 | Kind = 3 | |
| 1 | 1 | Len = 48 | |
| 2 | 1 | CCID | CCID that produced the sample; MUST equal the selected CCID of the leg |
| 3 | 1 | Flags | bit 0 new loss event, bit 1 application-limited, bit 2 ECN counts valid, bit 3 delay valid, bit 4 `rmode` (CCID-4 gradual mode), bit 5 `qdelay_us` carries NADA `x_curr`, bit 6 `elapsed_us` valid, bit 7 = 0 |
| 4 | 4 | interval_us | Measurement interval |
| 8 | 8 | recv_rate | Bytes per second |
| 16 | 4 | loss_event_rate_ppm | TFRC `p` x 10^6 |
| 20 | 4 | recv_pkts | |
| 24 | 4 | lost_pkts | |
| 28 | 4 | ce_pkts | |
| 32 | 4 | qdelay_us | Queueing delay, or `x_curr` |
| 36 | 4 | owd_trend | Signed, microseconds per second |
| 40 | 4 | elapsed_us | Receiver hold time: from the arrival of the DATA packet whose `tstamp` is echoed in `orig_tstamp` to the sending of this packet (the `t_delay` of [RFC5348] Section 3.2.2, the Elapsed Time of DCCP) |
| 44 | 4 | qdelay_raw_us | Filtered queueing delay `d_queue` (CCID-4; 0 otherwise) |

The TX half computes the RTT sample as `now - orig_tstamp - elapsed_us` (rounded to the 1 ms resolution of `orig_tstamp`, Section 4.3). Without this correction the RTT seen by the relay (`input-inter.c:602-604`) and by the server (`input.c:640`) includes the time between the last DATA packet and the feedback, which biases BBR's `min_rtt` and CCID-4's estimates upwards.

#### 8.2.2 Legacy `transm_r` in ACK and FEEDBACK

The fixed-header `transm_r` of every ACK and FEEDBACK keeps a usable CCID-0 meaning (a rate in bytes per second), because CCID-0 relays upstream add it to a 32-bit sum (`input-inter.c:596-600`) and CCIDs 1 to 4 use it as a cap for legacy reporters (Section 9.3). Its value, written by `ops->legacy_rate()`:

| Selected CCID of the RX half | `transm_r` |
| --- | --- |
| 0 | Unchanged: Section 2.1, including `0xFFFFFFFF` when no loss was seen |
| 1 to 4 | If `p > 0`: `min(X_eq, 2 * X_recv)`, with `X_eq` the equation rate of Section 5.2.2 item 1 computed from the receiver's own RTT estimate and `p`; if `p = 0`: `2 * X_recv` (the receive limit of [RFC5348] Section 4.3). Saturated to `0xFFFFFFFE`. `0` when nothing was received in the interval (CCID-0 relays ignore `transm_r = 0`, `input-inter.c:596`) |

Once a non-zero CCID has been selected for its RX half, a node MUST NOT write `0xFFFFFFFF` in `transm_r`, so that a CCID-0 relay upstream never adds the "no limit" value to its 32-bit sum.

### 8.3 Native GMTP: the CC packet

#### 8.3.1 Why not extend the existing handshake packets

Round 1 of this document carried OFFER and SELECT as header extensions of native REQUEST, REGISTER, REGISTER_REPLY and ROUTE_NOTIFY. Legacy nodes break that design (GMTP-REV, finding 1; each step re-checked against `main` at `67c9ba237`):

1. **REGISTER.** A legacy relay builds its upstream REGISTER with `gmtp_inter_make_register()` (`gmtp-inter/build.c:509-540`), which places its `relay_id` at the tail of the header, after whatever extension it copied; a server then reads the extension octets as the relay id (`gmtp/host/net/gmtp/ipv4.c:1050`, `ipv4.c:1119`).
2. **REGISTER_REPLY and ROUTE_NOTIFY.** `gmtp_add_relayid()` (`gmtp/host/net/gmtp/proto.c:466-496`) appends a relay entry at the end of a REGISTER_REPLY, after any extension, so receivers that read the relay list at its fixed offset read the extension instead. A legacy relay rebuilds ROUTE_NOTIFY with `gmtp_inter_make_route_hdr()` (`gmtp-inter/build.c:40-77`, called at `input-inter.c:285` and `input-inter.c:470`), which copies `36 + 2 + 20 * nrelays` octets and loses or shifts an extension; `gmtp_make_route_notify()` (`output.c:309-331`, copy at `output.c:325`) copies the whole `hdrlen`, so an extension written by the server for the client travels upstream instead.
3. **Who answered.** A relay answers an intercepted REQUEST with a REQUESTNOTIFY whose IP source is the server's address (`input-inter.c:126-132`: `gmtp_inter_build_and_send_pkt(skb, iph->daddr, iph->saddr, ...)`). The client cannot tell from addresses whether a SELECT came from the relay that will serve it, from the server through a legacy relay, or from a relay further upstream. Only the `relay_id` in REQUESTNOTIFY (`gmtp-inter/build.c:115`, copied from `gmtp_info->relay_id`, `GMTP_RELAY_ID_LEN` = 16) identifies the serving relay.

#### 8.3.2 Packet type

This document allocates a new packet type:

```c
/* include/uapi/linux/gmtp.h, core/include/gmtp/wire.h */
	GMTP_PKT_DELEGATE_REPLY,   /* 20 */
	GMTP_PKT_CC,               /* 21: congestion control negotiation */
	GMTP_PKT_INVALID,          /* 22 (was 21) */

struct gmtp_hdr_cc {           /* variable part, 4 octets */
	__u8   version;            /* 1 */
	__u8   reserved;           /* 0 */
	__be16 elem_len;           /* octets of elements that follow, incl. PAD */
};
```

1. The type field is 5 bits (`__u8 type:5`, `include/uapi/linux/gmtp.h:89`), so 21 fits. `gmtp_packet_hdr_variable_len(GMTP_PKT_CC)` = 4 and `GMTP_WIRE_INVALID` moves with it to 22 (`core/include/gmtp/wire.h:58`); `tests/unit/test_kernel_layout.c:41` (and the loop at `:46`) keeps the two sentinels equal for the *native* codec. The GMTP-UDP type limit is a separate constant, `GMTP_UDP_MAX_TYPE = 20`: Profile 1 rule P3 must keep testing `type > 20`, not `type >= GMTP_WIRE_INVALID`, or type 21 would become valid over UDP once the native sentinel moves (it is used today by `core/wire/wire.c:137` and `:215`, `tests/unit/test_wire.c:188` and `:245`, `tests/fuzz/fuzz_udp.c:32`, and vector `NEG-P3-type21` in `tests/vectors/gmtp-over-udp/gen_vectors.c:1022`). Section 8.4 item 4 amends P3 accordingly.
2. Fixed header: `version` = 1; `type` = 21; `hdrlen` = 36 + 4 + `elem_len`; `relay` = 1 when sent by a relay; `sport`, `dport` and `flowname` those of the connection; `seq` = 0; `server_rtt` = 0; `transm_r` = 0. A CC packet has no payload. `elem_len` is a multiple of 4 (PAD elements fill), so `hdrlen` stays 4-aligned.
3. Elements: one OFFER (downstream to upstream) or one SELECT (upstream to downstream). Any other element is ignored.
4. A CC packet is addressed like the ACKs of the same connection: to the connected peer address and port of the sending socket (for a client and a relay, the server's address). A CCID-capable relay intercepts a CC packet for a flow it serves at the same point where it intercepts ACKs, answers it, and does not forward it.

#### 8.3.3 Behaviour of legacy nodes

1. **Legacy server or client:** `gmtp_check_packet()` discards any packet with `type >= GMTP_PKT_INVALID` (`input.c:913-916`) without sending RESET. The CC sender therefore sees no answer and falls back to CCID-0 after its retransmissions (Section 8.5).
2. **Legacy relay:** `hook_func_pre_routing()` (`gmtp-inter/gmtp-inter.c:189-232`) has no case for type 21; the `default` case (`gmtp-inter.c:227-231`) finds no relay entry for the destination and returns `NF_ACCEPT`, so the packet is forwarded unchanged towards the server. The other hooks (`gmtp-inter.c:277`, `309`, `365`) have no case for it either. No legacy code rewrites the packet.

Negotiation therefore either reaches a CCID-capable node unchanged, or ends in silence and CCID-0.

#### 8.3.4 FEEDBACK in native ACK and FEEDBACK

The FEEDBACK element is carried in native ACK and FEEDBACK as a header extension placed right after the variable part, that is at octet 40 of an ACK (`struct gmtp_hdr_ack`, 4 octets) and at octet 44 of a FEEDBACK (`struct gmtp_hdr_feedback`, 8 octets including padding):

```
+--------+--------+--------+--------+
| Magic  | ExtLen | Version| Rsvd   |   Magic = 0xC7, Version = 1
+--------+--------+--------+--------+
|  elements ... (one FEEDBACK, PAD)  |
+-----------------------------------+
```

1. `ExtLen` counts octets from Magic to the end of the extension and is a multiple of 4. Alignment is relative to the start of the extension (Profile 1 guarantees that the variable part ends on a 4-octet boundary). `hdrlen` = 36 + variable length + `ExtLen`.
2. A receiver that finds `hdrlen` larger than the type requires, Magic 0xC7 and Version 1 parses the elements; otherwise it ignores the extra octets.
3. This is safe with legacy nodes. ACK and FEEDBACK carry no payload. `gmtp_check_packet()` accepts `hdrlen` above the minimum (`input.c:920`). A legacy server reads only `orig_tstamp` and `transm_r` (`input.c:629-658`). A legacy relay reads only the fixed fields and then drops ACKs (`input-inter.c:501-541`) or consumes FEEDBACK (`input-inter.c:582-606`); it never forwards or rewrites them.
4. The extension is sent only after the sender accepted a SELECT on that leg. No other native packet type carries an extension.

### 8.4 GMTP over UDP: option 0x85

On GMTP-UDP legs the elements travel in a shim option, because shim options are per hop and are created and removed by each node (`gmtp-over-udp.md` Section 4.3), so the legacy rewrite hazards of Section 8.3.1 do not apply:

| Field | Value |
| --- | --- |
| Option type | `0x85`, skip bit set (a GMTP-UDP node that does not implement this document ignores it, rule O2). Not repeatable. Per hop: not copied by a relay onto its other legs (`gmtp-over-udp.md` Section 7.4) |
| Length | 4 + length of the elements (Type, Length, Version, Reserved, elements); the shim is padded with PAD1 or PADN as usual |
| Value | `Version (1 octet) = 1`, `Reserved (1 octet) = 0`, then elements of Section 8.2 |
| Allowed in | OFFER: REQUEST, REGISTER. SELECT: REQUESTNOTIFY, REGISTER_REPLY. FEEDBACK: ACK, FEEDBACK |

1. Packet type 21 MUST NOT be sent over UDP: Profile 1 rule P3 discards type above 20 (`gmtp-over-udp.md` Section 5.4, vector `NEG-P3-type21`), and the option already reaches every hop. Implementations MUST test this with a constant that does not move with the native sentinel (`GMTP_UDP_MAX_TYPE = 20`, Section 8.3.2 item 1).
2. Selector identity: on GMTP-UDP the SELECT arrives in the REQUESTNOTIFY or REGISTER_REPLY of the node that answers the request at that hop, so the selector id is informational; the receiver still checks the nonce.
3. **Gateways** (`gmtp-over-udp.md` Section 9) terminate negotiation on each side: they negotiate the native leg with CC packets and the UDP leg with option 0x85, and never translate one into the other. On the native side they never put option content into a native header.
4. This document amends `gmtp-over-udp.md` (issue A):
    - the option table of Section 4.3 gains the 0x85 row above;
    - O4 gains the element checks of Section 8.2;
    - O5 lists the allowed packet types above;
    - Sections 5.3 and 5.4 note that a native ACK or FEEDBACK may carry the extension of Section 8.3.4, which a gateway removes (setting `hdrlen` exactly) like any other extension;
    - P3 is reworded from `type > 20` (`GMTP_PKT_INVALID` is 21) to `type > GMTP_UDP_MAX_TYPE` (20): type 21 is the native CC packet and stays invalid over UDP, and the test is not `type >= GMTP_WIRE_INVALID`;
    - Section 7.4 (the "Per-hop options" paragraph) adds 0x85 to the list of options that a relay or gateway MUST NOT copy onto another leg (today that list is PATH_TOKEN, COOKIE, ORIGIN, KEEPALIVE, TARGET and UNICAST);
    - Section 9 states the gateway rule of item 3.

    A GMTP-UDP relay that does not implement this document and does not forward option 0x85 yields the CCID-0 outcome with no retransmission of the OFFER (Section 8.5 item 5).

#### 8.4.1 Examples

OFFER in a REQUEST, preference `[4, 1]` with ECN capability, nonce `0x0A0B0C0D`:

```
85 0E              option 0x85, length 14
01 00              version 1, reserved
01 0A 01 02 0A 0B 0C 0D 04 01   OFFER: kind 1, len 10, flags ECN, N 2, nonce, CCIDs 4, 1
                   (the shim is then padded to a multiple of 4 octets with PAD1 or PADN)
```

Native CC packet with the same OFFER (octets 0..3 of the fixed header in the Profile 1 encoding: `version | type << 2` = `0x01 | 0x54` = `0x55`, `hdrlen` = 52 little-endian; the variable part is big-endian):

```
55 00 34 00 ...    fixed header (36 octets), type 21, hdrlen 52
01 00 00 0C        gmtp_hdr_cc: version 1, reserved, elem_len 12
01 0A 01 02 0A 0B 0C 0D 04 01 00 00   OFFER + two PAD
```

SELECT answering it from a relay whose `relay_id` is `R[0..15]`, CCID-4 with ECN, feedback once per RTT:

```
02 1A 04 01 00 00 0A 0B 0C 0D R0 .. R15
```

### 8.5 Procedure on a unicast leg

1. **Offer.** A downstream end that has a preference list other than `{0}` sends an OFFER with its list (CCID-0 appended unless strict, Section 7.1.4) and a fresh non-zero 32-bit nonce taken from `gmtp_hal_random_bytes()` (`hal/include/gmtp_hal.h:366-369`; it cannot fail), once its own handshake is complete:
    - native client: in a CC packet, after it received REQUESTNOTIFY and sent its ACK;
    - native relay registering upstream, or a client that promoted itself to relay (`gmtp_v4_promote_request()`, `gmtp/host/net/gmtp/ipv4.c:1386`): in a CC packet, after it received REGISTER_REPLY;
    - GMTP-UDP: in option 0x85 of its REQUEST or REGISTER (Section 8.4). The OFFER is not retransmitted separately.

    A native CC packet without an answer is sent again after 1 s, at most 3 times (4 transmissions), then the downstream end gives up: the leg runs CCID-0 (or fails, with `strict`, item 5) **[GMTP choice]**. The nonce is produced by the framework (`gmtp_cc_leg_build_offer()`), which is not a CCID callback and may call the HAL; it is not drawn from `gmtp_cc_rand32()` (Section 6.3 rules 1 and 6).
2. **Select.** A CCID-capable upstream end that receives an OFFER chooses by server priority (Section 8.1 item 3) and answers with a SELECT carrying the same nonce and its own `relay_id` (16 zero octets for a server): in a CC packet (native) or in option 0x85 of REQUESTNOTIFY or REGISTER_REPLY (GMTP-UDP). It answers a retransmitted OFFER with the same SELECT. ECN is on only if both ends set the ECN flag and the local transport has `GMTP_HAL_TP_CAP_ECN`; L4S only if the selected CCID uses it and the configuration allows it (Section 5.5.3). With no common CCID it sets REJECT and CCID 0.

    **Relay-built REGISTER_REPLY (native).** A CCID-capable relay that *builds* a REGISTER_REPLY because it already carries the flow and is answering a new REGISTER (`gmtp_inter_make_register_reply_hdr()`, `gmtp-inter/build.c:190-225`, also used by `gmtp_inter_send_reply_to_relay()`, `input-inter.c:296-319`) MUST append its own entry in the existing `gmtp_add_relayid()` encoding (`gmtp/host/net/gmtp/proto.c:466-496`: a 20-octet `struct gmtp_hdr_relay` with `relay_id` and `relay_ip`, `nrelays` incremented, `hdrlen` grown by 20). Today that builder allocates only 38 octets (`sizeof(struct gmtp_hdr) + sizeof(struct gmtp_hdr_register_reply)`), so `nrelays = 0` and there is no list. Without the entry, the expected-id rule of item 3 would be 16 zeros, a SELECT carrying the relay's non-zero `relay_id` would be ignored, and every relay-to-relay leg would stay on CCID-0. Appending the entry is safe for legacy nodes: the relay list is the designed mechanism, and a legacy relay that later forwards the packet appends its own entry and copies `36 + 2 + 20 * nrelays` octets (`gmtp-inter/build.c:40-77`). Transit replies already gain an entry (`gmtp_add_relayid()` at `input-inter.c:280` and `:453`). A server-built REGISTER_REPLY is unchanged and has `nrelays = 0` when no other node has appended an entry.
3. **Checks at the downstream end.** It accepts a SELECT only if all hold:
    - the nonce equals the nonce of its outstanding OFFER, and the CCID was in that OFFER (or is 0 with REJECT);
    - native only: the selector id equals the expected upstream id. For a client this is the `relay_id` of the REQUESTNOTIFY it received (Section 8.3.1 item 3; all zeros when the server answered). For a registering relay or a self-promoted client it is the nearest upstream entry of the relay list of the REGISTER_REPLY it received, that is the last entry appended by another node, or all zeros when the list has no such entry. With the MUST of item 2, a REGISTER_REPLY built by a CCID-capable upstream relay has that relay's entry as the last (and usually the only) one, so the check succeeds; a server-built reply with an empty list still expects 16 zeros.

    A SELECT that fails a check is ignored (and counted). The nonce (32 bits of `gmtp_hal_random_bytes()`) is what rejects stale, replayed or blind off-path answers. The selector-id check binds a native SELECT to the node that will send the media (for example it rejects a SELECT from the server when a legacy relay in the middle is the one that actually serves the client). The selector id itself is public (it already appears in REQUESTNOTIFY, REGISTER and relay lists) and is not a secret; a self-promoted client's `relay_id` is even predictable: `IP(4) + port(2)` followed by zeros (`gmtp/host/net/gmtp/ipv4.c:1405-1406`), unlike the MD5 ids of relays (`gmtp_build_relay_id()`, `proto.c:366-417`).
4. **Confirmation.** The upstream end keeps running CCID-0 on the leg until it receives the first FEEDBACK element whose CCID equals the selected CCID from that downstream end (in an ACK or FEEDBACK, Section 8.3.4 or 8.4). Only then does it switch the TX half, as follows. The framework writes the rate the leg is already using (the server's `tx_ucc_rate` or the relay's `required_tx`, already bounded by the floor of Section 9.4) into `ctx->start_rate` and the current smoothed RTT into `ctx->start_srtt_us`, then calls `ops->tx_init()`. The CCID MUST start from those seeds rather than from its cold-start rate (`W_init / R` for CCID-1, Startup for CCID-3, `r_ref = RMIN` for CCID-4), so that a stream already running at the media rate does not drop and restart. `start_rate = 0` only if no rate is known yet (a cold start). The negotiated CCID then remains the CCID of the leg for the lifetime of the connection; there is no later re-negotiation. The downstream end, once it accepted the SELECT, sends the element in every later ACK and FEEDBACK. If three consecutive ACK or FEEDBACK packets from the downstream end carry no such element, the upstream end keeps CCID-0 on that leg for the lifetime of the connection and counts the event. A legacy relay between the two ends drops ACKs and consumes FEEDBACK (Section 8.3.4 item 3), so confirmation fails and the leg stays CCID-0, which is correct: the legacy relay, not the selector, sends the media.
5. **No answer.**
    - Native: no accepted SELECT after the retransmissions of item 1 means the upstream end is legacy, or the path holds a legacy relay: the leg runs CCID-0.
    - GMTP-UDP: the OFFER travels in the REQUEST or REGISTER and is not retransmitted separately, so the absence of a SELECT in the corresponding REQUESTNOTIFY or REGISTER_REPLY is final at that first reply (or when the handshake fails). A GMTP-UDP relay that does not implement this document and does not forward option 0x85 likewise yields CCID-0, with no further retries (Section 8.4).

    With `strict`, or on a SELECT with REJECT, the downstream end sends RESET (`GMTP_RESET_CODE_MANDATORY_ERROR`) instead (Section 7.1.4); without `strict`, a REJECT means CCID-0.
6. **Re-negotiation.** There is none. The *negotiated* CCID is fixed for the lifetime of the connection, as in DCCP. CCID-0 runs until confirmation (item 4); that hand-over is not a re-negotiation.

### 8.6 Procedure on a multicast leg

The media of a channel reaches all clients of a relay as one stream with one rate, so the relay cannot honour different CCIDs for different clients on that leg.

1. **Fixed by policy.** The relay fixes the leg's CCID once, when it creates the leg (first client of the flow on that channel): the first CCID of `cc.down.prefer` that is allowed and has `GMTP_CC_OPS_F_MCAST_OK`. Later clients never change it, whether they join, leave or are legacy.
2. **Per-client answer.** Every OFFER from a client of that leg is answered with a SELECT naming the leg's CCID. If the OFFER does not contain it, the SELECT sets REJECT. The SELECT configures the client's RX half; it matters only if the client is or becomes a reporter, because non-reporters send no FEEDBACK.
3. **Rejected clients.** A non-strict client that gets REJECT receives the media normally and, if elected reporter, behaves as a legacy reporter (CCID-0 feedback). A strict client sends RESET with `GMTP_RESET_CODE_MANDATORY_ERROR`, or, when the relay implementation supports per-client rates (for example on the unicast tree of `gmtp-over-udp.md` Section 8.4), the relay MAY instead serve it on a separate leg with its own rate and negotiated CCID.
4. **Confirmation per reporter slot.** Each reporter slot (Section 9.1) is unconfirmed until the first FEEDBACK element with the leg's CCID arrives from that reporter; an unconfirmed slot, or the slot of a legacy or rejected reporter, is a legacy cap (Section 9.3).
5. **Late joins and re-election.** A client that joins later gets the SELECT for the existing leg. A client elected reporter later (by `max_nclients` in REQUESTNOTIFY or by ELECT_RESPONSE with `GMTP_ELECT_AUTO`, Section 2.2 item 5) gets a new, unconfirmed slot; its RX half already knows the leg's CCID if it offered.

### 8.7 Mixed CCIDs along a path

Each leg runs the CCID it negotiated. A relay may run CCID-2 upstream and CCID-4 towards its clients; the upstream leg sees the relay's `transm_r`, which is the minimum of what its downstream legs allow (Section 4.1, Section 9.3 item 4).

## 9. Relay and multicast-tree aggregation

### 9.1 Reporter slots

On a multicast leg the TX half keeps up to `GMTP_CC_MAX_REPORTERS = 8` reporter slots **[GMTP choice]**, each with `rep_priv_size` bytes of CCID state, the last sample, its arrival time and a *confirmed* bit (Section 8.6 item 4). A slot is created when a reporter is elected (Section 2.2 item 5) and freed when the reporter leaves or times out. With one reporter per six clients, 8 slots are filled at about 43 clients. The number of reporters a relay elects is unchanged by this document. When more than 8 reporters exist, the framework keeps the 8 most representative: largest `nclients` reported in FEEDBACK first, then earliest election; it does **not** keep the lowest rates, so that a few slow receivers cannot capture all slots. Reporters without a slot are legacy caps (Section 9.3). A slot is *stale* when its last sample is older than the CCID's no-feedback interval.

### 9.2 Aggregation rule per CCID

CCID-0 keeps the mean of Section 2.2 (bit-for-bit rule). CCIDs 1 to 4 aggregate towards the most constrained confirmed, non-stale, non-excluded slot (Section 9.4), following TFMCC's current limiting receiver [RFC4654]:

| CCID | Leg rate | Controlling reporter |
| --- | --- | --- |
| 0 | `round(sum_feedbacks / nfeedbacks)` every `4 x (server_rtt + clients_rtt)`, halved without reports, floor `transm_r / 8` | none (mean) |
| 1 | Minimum over slots of the TFRC rate of each slot (Section 5.2.2 item 7) | The slot with the minimum (CLR) |
| 2 | CUBIC on the samples of the slot whose `recv_rate` is lowest; a congestion event in any slot is a congestion event of the leg (at most one per RTT) | Lowest `recv_rate` |
| 3 | `max_bw` = minimum over slots of each slot's windowed maximum; `min_rtt` = minimum over slots; loss and CE rates per round = maximum over slots | Slot that sets `max_bw` |
| 4 | NADA on the slot with the largest `x_curr`; loss bound with the maximum loss fraction | Largest `x_curr` |

In every case the result is then clamped to `[rate_min, rate_max]` (Section 9.4). The controlling reporter is exported as `limiting_reporter` (Section 6.7). Switching the controlling reporter does not reset the controller state.

### 9.3 Legacy reporters and mixed trees

1. A FEEDBACK without a FEEDBACK element (a legacy or rejected reporter, a reporter without a slot, or a CCID-capable reporter before confirmation) yields a sample with `GMTP_CC_FB_LEGACY` and `legacy_rate = transm_r` (Section 4.2).
2. For CCIDs 1 to 4 a legacy sample is an **upper bound**: the leg rate is `min(CCID rate, min over legacy samples younger than the no-feedback interval of legacy_rate)`, and the floor of Section 9.4 still applies. The value `0xFFFFFFFF` ("no loss seen", only ever sent by CCID-0 receivers, Section 8.2.2) imposes no bound. Legacy samples never feed the CCID's model.
3. When it elects reporters, a relay SHOULD prefer clients that offered the leg's CCID (it knows from their OFFER), so that the model is fed by capable reporters; when none is available the leg is effectively capped by the legacy rates.
4. **Upstream propagation.** Whatever the CCIDs, a relay advertises upstream `transm_r = min(rep_rate() of every downstream leg, its own configured limits)`, written as in Section 8.2.2, and in the FEEDBACK element of its upstream leg (if confirmed) the samples measured on that upstream leg. The upstream leg's controller therefore reacts to its own path and is capped by the tree below it, which is the behaviour of today's `transm_r` chain.

### 9.4 Leg floor and under-rate behaviour

Aggregating towards the slowest receiver lets one receiver, or an attacker posing as one, drive the rate of a whole leg towards zero; TFMCC warns that a very low calculated rate "might render it useless" for the other receivers ([RFC4654] Section 6). GMTP bounds this as follows.

1. **Floor.** Every leg running CCID 1 to 4 has a floor `rate_min`, by default `media_rate / 4` **[GMTP choice]**: the same floor that the server applies today (`input.c:645-651`), so a CCID never asks the server for less than it would accept. CCID-0 keeps its own floor, `transm_r / 8` (`mcc-inter.c:78-79`). `rate_min` is configurable (`gmtp_cc_params.rate_min`, validated in Section 6.3) and is never 0 for CCIDs 1 to 4.

    On a server, `ctx->media_rate` is `tx_media_rate`. On a relay, `gmtp-inter` has no media-rate field: `ctx->media_rate` is the server-announced `transm_r` of the REGISTER_REPLY that created the entry (`output.c:262` at the server, stored at `input-inter.c:440`) and is refreshed from DATA (`output.c:99`; `gmtp_update_stats()` at `input-inter.c:681`). The value is unauthenticated (any on-path node can write `transm_r`). It is treated as unset (0) until a packet carries a `transm_r` that is neither 0 nor `0xFFFFFFFF` (the entry is initialised to `UINT_MAX`, `gmtp-inter/hash-inter.c:103`). If `media_rate` is still unset and `rate_min` is 0, `validate_params()` rejects CCIDs 1 to 4 and negotiation does not offer them (Section 6.3 rule 7).
2. **Exclusion.** A slot whose own rate stays below `rate_min` for longer than `8 x srtt` (at least 2 s) **[GMTP choice]** is *excluded*: it stops taking part in the aggregation of Section 9.2, keeps being measured, and returns once its rate is at or above `rate_min` for the same time. For a confirmed slot the rate is the CCID's rate for that slot; for a legacy or unconfirmed slot it is the slot's `legacy_rate` (`transm_r`, Section 9.3 items 1-2 and Section 8.6 item 4), so a reporter that omits the FEEDBACK element cannot avoid exclusion. Excluded slots are counted in `n_floor_excluded` and `gmtp_cc_floor_excluded_total` (Section 6.7). If every slot is excluded the leg runs at `rate_min`.
3. **What happens to the slow receiver.** The relay MAY move an excluded reporter's clients to another relay with DELEGATE, or serve them on a separate leg where its implementation supports per-client rates. Otherwise they keep receiving the leg's rate and lose what their path cannot carry.
4. **Under-rate queue.** When the leg's media arrives faster than the leg's allowed rate (for example, the server sends at `rate_min` while the relay's leg rate is lower, or the upstream rate rises before the leg rate does), a relay running CCID 1 to 4 holds the excess in a bounded per-leg queue of at most 500 ms of media at `media_rate` **[GMTP choice]** and, when it is full, drops from the head (the oldest packets, which are the least useful for live media). This replaces, for these CCIDs, CCID-0's `gmtp_inter_mcc_delay()` (`mcc-inter.c:13-37`), which only delays the forwarding path and never bounds the backlog. Dropped packets are counted.

## 10. Shared structures for upstreaming (Linux)

#47 requires a section on what could be shared with Linux if GMTP is proposed upstream. It is a design note: nothing in Sections 5 to 9 depends on it, and the implementation MUST NOT call into `net/ipv4/tcp_*` (Section 1.3).

### 10.1 What Linux provides today

1. **`struct tcp_congestion_ops`** (`include/net/tcp.h`): per-socket pluggable TCP congestion control, with either `cong_avoid()` (classic window response) or `cong_control()` (full control with a `struct rate_sample`), plus `ssthresh()`, `undo_cwnd()`, `pkts_acked()`, `cwnd_event()`, `get_info()`, `init()`, `release()`, a `name`, a `key` and `flags`. The registry (`net/ipv4/tcp_cong.c`) offers `tcp_register_congestion_control()`, `tcp_ca_find()`, `tcp_set_congestion_control(sk, name, load, cap_net_admin)` and the `net.ipv4.tcp_congestion_control`, `tcp_allowed_congestion_control` and `tcp_available_congestion_control` sysctls. Unprivileged sockets may only select allowed algorithms ([TCP7]).
2. **Pacing.** A transport sets `sk->sk_pacing_rate`; the `fq` qdisc then spaces the packets of each socket ([TC-FQ], `net/sched/sch_fq.c` header comment); `SO_MAX_PACING_RATE` caps it. TCP also paces internally when `fq` is absent.
3. **Windowed min/max** (`lib/win_minmax.c`, used by `tcp_bbr.c` through `minmax_running_max()`).
4. **ECN helpers** (`include/net/inet_ecn.h`) and the DualPI2 qdisc (`net/sched/sch_dualpi2.c`) implementing [RFC9332].
5. **DCCP is gone.** DCCP, including its CCID framework, was removed from mainline in Linux 6.16 (commit `2a63dd0edf388802074f1d4d6b588a3b4c380688`; [LWN-DCCP]). There is no in-tree datagram CCID framework to reuse.

### 10.2 Why GMTP cannot use `tcp_congestion_ops` directly

1. Every callback takes a `struct sock *` that must be a `tcp_sock`; the helpers (`tcp_slow_start()`, `tcp_cong_avoid_ai()`, `tcp_reno_*`) read and write `tcp_sock` fields (`snd_cwnd`, `snd_ssthresh`, `prior_cwnd`).
2. The model is a window clocked by per-packet ACKs and SACK-based loss recovery (`ca_state`, `undo_cwnd`). GMTP has periodic, receiver-computed feedback and multicast legs with several reporters.
3. The algorithms are keyed by name and loaded as modules for TCP only; registering a GMTP controller there would expose it to TCP sockets.

### 10.3 What could be shared

| Item | Proposal | Benefit |
| --- | --- | --- |
| Pacing | GMTP sockets set `sk->sk_pacing_rate = gmtp_cc_leg_pacing()` and stamp `skb->tstamp` (earliest departure time) so that `fq` paces them, instead of the jiffies token bucket of `gmtp_flush_write_queue()`; honour `SO_MAX_PACING_RATE` | Accurate pacing at high rates, less CPU, same mechanism as TCP and QUIC stacks |
| Windowed min/max | Use `lib/win_minmax.c` in the kernel build of `gmtp_cc_minmax_*` (the portable copy stays in `core/` for other ports) | No duplicate code in the kernel |
| ECN | Use `INET_ECN_*` helpers to read and set the codepoint in the kernel HAL adapter | Correct ECT(0)/ECT(1)/CE handling, DualPI2 interoperability |
| Registry semantics | Mirror the TCP sysctl model: `net.gmtp.cc_default`, `net.gmtp.cc_allowed`, unprivileged selection only from the allowed list, module reference per socket | Familiar to reviewers; same security model |
| `get_info` / diagnostics | Expose `struct gmtp_cc_info` through `inet_diag` like `union tcp_cc_info` | `ss -i` style tooling |
| A generic rate-sample struct | Propose a transport-neutral `struct cc_rate_sample` (delivered bytes, interval, losses, CE, RTT) usable by TCP's `cong_control()` and by datagram transports | Would let a future BBR or CUBIC core be shared by TCP, GMTP and in-kernel QUIC; a larger upstream discussion, out of scope for GMTP v1 |

### 10.4 Upstream path

1. Keep `core/` CCIDs independent of TCP; the kernel adapter maps them onto pacing and ECN helpers only.
2. Submit GMTP with CCID-0 and CCID-1 first (the smallest, equation-based set, closest to what DCCP offered), then the others as separate patches with their benchmark results.
3. Propose the generic rate sample only after two transports use it.

## 11. Verification and comparative benchmark plan

### 11.1 Unit tests (`tests/core/cc/`, run in CI on every port's toolchain)

1. **Math helpers:** `gmtp_cc_isqrt64`, `gmtp_cc_icbrt64` (exhaustive over boundaries `2^k - 1`, `2^k`, cubes and their neighbours, `UINT64_MAX`), `gmtp_cc_mul_q16` (saturation at `2^62`), `gmtp_cc_muldiv64` and `gmtp_cc_smuldiv64` (at and around their preconditions; product overflow; the add-overflow case `a = 0xAAAAAAAAAAAAAAAB`, `b = 3`, `c = 2`; other saturating-add boundaries; negative operands for the signed wrapper), `gmtp_cc_exp_neg_q16`, `gmtp_cc_rand32` (fixed seed, known sequence), min/max filter window expiry.
2. **TFRC equation:** the fixed-point `f(p)` of Section 5.2.2 item 1 against the floating-point equation over the grid of Section 11.2.
3. **Wire:** every element of Section 8.2 encoded and decoded; the examples of Section 8.4.1 as byte vectors; every malformed case of Section 8.2 (a negative vector each); the CC packet of Section 8.3.2 and the ACK/FEEDBACK extension of Section 8.3.4 (alignment, wrong magic or version ignored); a GMTP-UDP datagram with option `0x85` fed to a parser that does not know it (must be ignored, rule O2); a type-21 datagram over UDP (discarded, rule P3).
4. **Legacy safety (negative vectors for the three cases of Section 8.3.1):** a compliant sender never emits CC data in native REQUEST, REQUESTNOTIFY, REGISTER, REGISTER_REPLY or ROUTE_NOTIFY (checked on every packet built by the harness); a CC packet passes a model of the legacy relay hooks unchanged and is discarded by a model of legacy `gmtp_check_packet()`; an ACK and a FEEDBACK with the extension are processed by models of the legacy server and relay exactly as without it.
5. **Negotiation:** offer/select matrices (capable/legacy on each side, strict and non-strict, ECN with and without `GMTP_HAL_TP_CAP_ECN`), nonce mismatch, wrong selector id (server answering through a legacy relay), retransmission and give-up of Section 8.5 item 1, confirmation and its timeout and the seeded hand-over of Section 8.5 item 4, multicast leg with mixed, rejected, late and re-elected reporters (Section 8.6). Native registering-relay vectors: a server-built REGISTER_REPLY with an empty relay list (expected selector id 16 zeros, a SELECT with a non-zero id is ignored); a REGISTER_REPLY built by a CCID-capable upstream relay with that relay's own entry appended (Section 8.5 item 2; expected id is that entry, and a SELECT with it is accepted); the same with one or two further entries appended in transit (expected id is the last entry). GMTP-UDP: absence of SELECT in the first REQUESTNOTIFY or REGISTER_REPLY is final (Section 8.5 item 5).
6. **ABI:** the `_Static_assert` checks of Section 7.1.1 compiled for i686, x86-64, arm and arm64.
7. **Aggregation:** slot choice by representativeness, floor exclusion and return, under-rate queue bound and head drop (Section 9).
8. **L4S detector:** synthetic CE sequences with `d_queue` below and above `QDET` (Section 5.5.4): detection, release, and no detection on an L4S-only trace.
9. **CCID-0 golden traces:** recorded `transm_r` sequences of Section 5.1 item 5, including the 32-bit wrap with a `0xFFFFFFFF` reporter.
10. **Per-CCID reference traces:** each CCID is replayed against a floating-point reference model written in Python from the cited source (kept in `tests/core/cc/ref/`), on synthetic feedback sequences (step changes of capacity, random loss 0.1 % to 10 %, RTT 1 ms to 500 ms, CE fractions, delay ramps).
11. **Hygiene:** `tests/ci/check-core-hygiene.sh` (R1 to R9) on all new files; a build with `-ffreestanding -nostdlib` and a 32-bit target (no `__udivdi3`).

### 11.2 Accuracy bounds for 11.1 items 2 and 10 [GMTP choice]

| Quantity | Bound against the floating-point model |
| --- | --- |
| TFRC equation rate (CCID-1) | `max(0.2 % relative, 1 B/s)` for `p` in [10^-6, 1], RTT in [1 ms, 4000 s] and `s` in [64, 65535] octets. A replay of the fixed-point formula of Section 5.2.2 item 1 over 449 175 combinations of that range (grid in Section 5.2.2 item 1) gave a largest relative error of 0.13 % wherever the absolute error exceeded 1 B/s (GMTP-CRO, for this revision) |
| CUBIC window after 1000 steps (CCID-2) | 0.5 % relative |
| BBR pacing rate and state sequence (CCID-3) | identical state sequence with the same `ctx->rng` seed; 0.1 % relative rate |
| NADA `r_ref` after 1000 steps (CCID-4) | 1 % relative; `exp` table error below 0.1 % absolute |

CCID-0 is not held to these bounds: it keeps the table of `mcc_calc_x()` bit for bit (Section 2.1).

### 11.3 Benchmark (with #37 and #40)

**Arms.** CCID-0, 1, 2, 3, 4 (and, as research cells only, experimental 128 HighSpeed TCP and 129 H-TCP), against TCP CUBIC and TCP BBR (Linux, iperf3-style bulk and a DASH-style rate-limited client) and against Media over QUIC relays (moq-rs, the baseline of #40).

**Scenarios.** The #37 set: A1/A2 (binary-tree fairness, convergence and scale), B1 (reduced GÉANT, flash crowd and churn), C1 to C4 (RTT and loss heterogeneity, pure flash crowd, relay-chain depth, asymmetric access); plus three cells that the CCIDs need:

1. **Bufferbloat:** a bottleneck with a 500 ms drop-tail buffer, alone and with one competing TCP CUBIC flow.
2. **L4S:** a DualPI2 bottleneck (Linux `sch_dualpi2`, [RFC9332]; coupling factor `k = 2` and classic target 15 ms, the RFC defaults) with CCID-4 in L4S mode against a classic TCP CUBIC flow; a classic ECN bottleneck (FQ-CoDel or PIE with ECN) to test the detector of Section 5.5.4; and ECN disabled on the path as a negative control.
3. **High bandwidth-delay:** a 1 Gbit/s, 150 ms RTT relay trunk carrying 20 flows.

**Metrics (from #37 and Section 6.7).** Per receiver: goodput, loss, one-way and queueing delay (median, p95, p99), stall count and duration at a 1 s and a 200 ms playout buffer, startup time; per tree: Jain fairness index between flows and against TCP, convergence time after a step, control overhead (#45), CPU per Gbit/s at the relay. Each cell runs at least 10 seeds; results are reported with 95 % confidence intervals.

**Hypotheses to test** (not results): CCID-1 and CCID-4 reduce stalls versus CCID-0 in C1 and C4; CCID-2 and CCID-3 raise trunk utilisation in the high-BDP cell; CCID-4 keeps queueing delay below 20 ms in the L4S cell while staying within a Jain index of 0.9 of a competing classic flow; CCID-3 with `probe_rtt = 1` removes ProbeRTT dips without raising queueing delay. Each hypothesis is accepted or rejected in the benchmark report; this document is then updated (Section 14).

## 12. Security considerations

1. **Negotiation tampering.** An on-path attacker can drop a CC packet, an OFFER or a SELECT and force CCID-0, which is no worse than today. Blind off-path injection of a SELECT is stopped by the 32-bit nonce of Section 8.5 item 1, which comes from `gmtp_hal_random_bytes()`. The selector-id check of Section 8.5 item 3 only binds a native SELECT to the node that will send the media; the identifier itself is public (REQUESTNOTIFY, REGISTER, relay lists) and a self-promoted client's id is predictable (`ipv4.c:1405-1406`, Section 8.5 item 3). Neither the nonce nor the selector id stops an on-path attacker; integrity of control packets is the job of the authentication work of the GMTP security issues, not of this document.
2. **Lying feedback.** A reporter can report a higher rate or a lower loss than it saw, as with any receiver-driven controller (TFRC has the same exposure, [RFC5348] Section 10). Minimum aggregation (Section 9.2) means a lying receiver cannot raise the rate above what the *other* reporters allow, only fail to lower it for itself; relays SHOULD cross-check reported `recv_rate` against the rate they actually sent and ignore samples above it. DCCP CCID 3 and 4 relied on ECN nonce verification ([RFC5622] Section 9); the ECN nonce (RFC 3540) was reclassified as Historic by [RFC8311], so this document does not use it, and the ECT(1) codepoint it used is the L4S identifier [RFC9331].
3. **Rate collapse by a slow or lying receiver.** The opposite lie is worse for a tree: TFMCC notes that a receiver can claim "a very low calculated rate", which "will reduce the rate of the multicast session and might render it useless" ([RFC4654] Section 6). Minimum aggregation is exposed to this. The floor `rate_min`, the exclusion of slots below it (including legacy and unconfirmed slots, Section 9.4 item 2), the choice of slots by representativeness rather than by lowest rate, and the bounded under-rate queue (Section 9.4) *bound*, and do not remove, the attack: a reporter that keeps its rate just above `rate_min` is never excluded and can hold the whole leg at `media_rate / 4` (75 % below the media rate) for as long as it wishes. A relay can additionally move such a reporter's clients away (DELEGATE).
4. **Resource use.** Per-flow state is bounded by the sizes of Section 6.3 and by `GMTP_CC_MAX_REPORTERS`; experimental CCIDs require `CAP_NET_ADMIN` (Section 7.1.3); a node answers at most one OFFER per connection (retransmissions get the same SELECT), and a downstream end sends at most 4 CC packets per connection.
5. **Aggressive controllers.** CCID-2 and CCID-3 can take more than a TCP-friendly share on some paths; operators enable them through `cc_allowed`. TFRC-SP is Experimental ([RFC4828]) and BBR is an Experimental-track draft ([BBR-DRAFT]); the L4S mode of CCID-4 is experimental and off by default (Section 5.5.3). The UDP guidelines ([RFC8085] Section 3.1) require congestion control for UDP traffic, which every CCID provides.
6. **Network privacy.** CC elements carry rates and delays of the path, already observable by on-path devices from packet timing. The only identifier added is the selector's `relay_id` in SELECT, which the same relay already sends in REQUESTNOTIFY.

## 13. Implementation plan

The work is split into six issues, children of #47 (and of the #37 epic through #47). Each issue cites this document by section.

| Issue | Title | Content | Depends on |
| --- | --- | --- | --- |
| A (#138) | CC framework, CCID-0 migration, socket options, `libgmtp` config and negotiation | Sections 6, 7, 8, 9 and 5.1: `GMTP_PKT_CC` = 21, the ACK/FEEDBACK extension, option `0x85`, the fixed-layout UAPI structures, error mapping, legacy `transm_r`, reporter slots, floor and under-rate queue; HAL 0.3 amendment of ADR-0001; amendments of `gmtp-over-udp.md` (Section 8.4 item 4); golden traces | #61, #64 (PR #136, merged), #65 |
| B (#139) | CCID-1 `tfrc-sp` | Section 5.2, including the direct fixed-point `f(p)`; move loss history to `core/` | A |
| C (#140) | CCID-2 `cubic` | Section 5.3 | A |
| D (#141) | CCID-3 `bbr` | Section 5.4 | A |
| E (#142) | CCID-4 `lowlat` | Section 5.5, including the classic-bottleneck detector of Section 5.5.4; HAL 0.3 ECN in the UDP and kernel adapters | A |
| F (#143) | Comparative benchmark of CCIDs | Section 11.3, with #37 and #40 | B to E |

## 14. Open questions

1. **Timestamp resolution.** 1 ms timestamps limit BBR's `min_rtt` and CCID-4's delay estimate on short paths (Section 4.3). A microsecond timestamp element in ACK/FEEDBACK (not in DATA) could be added as element kind 4 after the benchmark.
2. **Native negotiation (resolved in Draft 2 and Draft 3).** Round 1 asked whether native unicast legs should negotiate in REGISTER_REPLY extensions or over a new control type. GMTP-REV showed that legacy rewrites break the extensions (Section 8.3.1); Draft 2 uses the CC packet `GMTP_PKT_CC` = 21 with the selector id and FEEDBACK confirmation (Sections 8.3 and 8.5). Draft 3 requires a CCID-capable relay that *builds* a REGISTER_REPLY to append its own relay-list entry, so the expected-id rule works on relay-to-relay legs (Section 8.5 item 2).
3. **Default of `probe_rtt`** for CCID-3 (Section 5.4.3).
4. **CCID-1 minimum interval default** (Section 5.2.2 item 3).
5. **BBR and ECN** (Section 5.4.1 item 5): follow the draft as it evolves.
6. **Reporter slots:** the slot count (8), the representativeness order of Section 9.1, the floor default `media_rate / 4` and the exclusion time of Section 9.4, and the choice of the controlling reporter for CCID-2.
7. **CCID-4 composition:** whether to add the GCC arrival-time filter (Section 3.3 item 4) after the benchmark.
8. **L4S classic-bottleneck detector** (Section 5.5.4): its thresholds and its limits, to be measured in the L4S cell of Section 11.3.
9. **Bind lock:** the #47 brief lists `bind()` among the calls after which the options are locked; Section 7.1.2 deliberately locks only at `connect()`/`listen()`. To confirm with Leandro.

## 15. References

All URLs were fetched on 2 December 2026 (HTTP 200). Linux sources are cited at the `master` branch of the mainline tree mirror on GitHub; the line numbers in this document refer to this repository at `67c9ba237`.

### 15.1 Normative

- [RFC2119] Bradner, S., "Key words for use in RFCs to Indicate Requirement Levels", BCP 14, RFC 2119, March 1997.
- [RFC8174] Leiba, B., "Ambiguity of Uppercase vs Lowercase in RFC 2119 Key Words", BCP 14, RFC 8174, May 2017.
- [RFC3168] Ramakrishnan, K., Floyd, S. and D. Black, "The Addition of Explicit Congestion Notification (ECN) to IP", RFC 3168, September 2001.
- [RFC4340] Kohler, E., Handley, M. and S. Floyd, "Datagram Congestion Control Protocol (DCCP)", RFC 4340, March 2006.
- [RFC5348] Floyd, S., Handley, M., Padhye, J. and J. Widmer, "TCP Friendly Rate Control (TFRC): Protocol Specification", RFC 5348, September 2008.
- [RFC4828] Floyd, S. and E. Kohler, "TCP Friendly Rate Control (TFRC): The Small-Packet (SP) Variant", RFC 4828, April 2007.
- [RFC9438] Xu, L., Ha, S., Rhee, I., Goel, V. and L. Eggert, Ed., "CUBIC for Fast and Long-Distance Networks", RFC 9438, August 2023.
- [RFC9406] Balasubramanian, P., Huang, Y. and M. Olson, "HyStart++: Modified Slow Start for TCP", RFC 9406, May 2023.
- [RFC8698] Zhu, X., Pan, R., Ramalho, M. and S. Mena, "Network-Assisted Dynamic Adaptation (NADA): A Unified Congestion Control Scheme for Real-Time Media", RFC 8698, February 2020.
- [RFC8257] Bensley, S., Thaler, D., Balasubramanian, P., Eggert, L. and G. Judd, "Data Center TCP (DCTCP): TCP Congestion Control for Data Centers", RFC 8257, October 2017.
- [RFC9331] De Schepper, K. and B. Briscoe, Ed., "The Explicit Congestion Notification (ECN) Protocol for Low Latency, Low Loss, and Scalable Throughput (L4S)", RFC 9331, January 2023.
- [RFC6817] Shalunov, S., Hazel, G., Iyengar, J. and M. Kuehlewind, "Low Extra Delay Background Transport (LEDBAT)", RFC 6817, December 2012.
- [BBR-DRAFT] Cardwell, N., Ed., Swett, I., Ed. and J. Beshay, Ed., "BBR Congestion Control", draft-ietf-ccwg-bbr-07 (work in progress, intended status Experimental), 2 November 2026.
- [GCC-DRAFT] Holmer, S., Lundin, H., Carlucci, G., De Cicco, L. and S. Mascolo, "A Google Congestion Control Algorithm for Real-Time Communication", draft-ietf-rmcat-gcc-02 (expired), July 2016.
- [SCREAMV2-DRAFT] Johansson, I., Westerlund, M. and M. Kuehlewind, "Self-Clocked Rate Adaptation for Multimedia", draft-ietf-ccwg-rfc8298bis-screamv2-03 (work in progress), 2 November 2026.

### 15.2 Informative

- [RFC3448] Handley, M., Floyd, S., Padhye, J. and J. Widmer, "TCP Friendly Rate Control (TFRC): Protocol Specification", RFC 3448, January 2003 (obsoleted by RFC 5348).
- [RFC4342] Floyd, S., Kohler, E. and J. Padhye, "Profile for Datagram Congestion Control Protocol (DCCP) Congestion Control ID 3: TCP-Friendly Rate Control (TFRC)", RFC 4342, March 2006.
- [RFC5622] Floyd, S. and E. Kohler, "Profile for Datagram Congestion Control Protocol (DCCP) Congestion ID 4: TCP-Friendly Rate Control for Small Packets (TFRC-SP)", RFC 5622, August 2009.
- [RFC4654] Widmer, J. and M. Handley, "TCP-Friendly Multicast Congestion Control (TFMCC): Protocol Specification", RFC 4654, August 2006.
- [RFC3649] Floyd, S., "HighSpeed TCP for Large Congestion Windows", RFC 3649, December 2003.
- [RFC8312] Rhee, I., Xu, L., Ha, S., Zimmermann, A., Eggert, L. and R. Scheffenegger, "CUBIC for Fast Long-Distance Networks", RFC 8312, February 2018 (obsoleted by RFC 9438).
- [RFC8298] Johansson, I. and Z. Sarker, "Self-Clocked Rate Adaptation for Multimedia", RFC 8298, December 2017.
- [RFC9330] Briscoe, B., Ed., De Schepper, K., Bagnulo, M. and G. White, "Low Latency, Low Loss, and Scalable Throughput (L4S) Internet Service: Architecture", RFC 9330, January 2023.
- [RFC9332] De Schepper, K., Briscoe, B., Ed. and G. White, "Dual-Queue Coupled Active Queue Management (AQM) for Low Latency, Low Loss, and Scalable Throughput (L4S)", RFC 9332, January 2023.
- [RFC8311] Black, D., "Relaxing Restrictions on Explicit Congestion Notification (ECN) Experimentation", RFC 8311, January 2018.
- [RFC8085] Eggert, L., Fairhurst, G. and G. Shepherd, "UDP Usage Guidelines", BCP 145, RFC 8085, March 2017.
- [RFC9743] Duke, M., Ed. and G. Fairhurst, Ed., "Specifying New Congestion Control Algorithms", BCP 133, RFC 9743, March 2025.
- [HTCP-DRAFT] Leith, D., "H-TCP: TCP Congestion Control for High Bandwidth-Delay Product Paths", draft-leith-tcp-htcp-06 (expired), April 2008.
- [LEITH-HTCP] Leith, D. and R. Shorten, "H-TCP: TCP for high-speed and long-distance networks", Proc. 2nd International Workshop on Protocols for Fast Long-Distance Networks (PFLDnet 2004), Argonne, 2004.
- [TCP7] Linux man-pages, "tcp(7)".
- [TC-FQ] Linux man-pages (iproute2), "tc-fq(8)".
- [LWN-DCCP] LWN.net, "net: Retire DCCP socket.", patch posting, article 1017099.
- [LINUX-TCP-H] Linux, `include/net/tcp.h` (`struct tcp_congestion_ops`).
- [LINUX-TCP-CONG] Linux, `net/ipv4/tcp_cong.c`.
- [LINUX-CUBIC] Linux, `net/ipv4/tcp_cubic.c`.
- [LINUX-BBR] Linux, `net/ipv4/tcp_bbr.c`.
- [LINUX-HTCP] Linux, `net/ipv4/tcp_htcp.c`.
- [LINUX-HSTCP] Linux, `net/ipv4/tcp_highspeed.c`.
- [LINUX-FQ] Linux, `net/sched/sch_fq.c`.
- [LINUX-MINMAX] Linux, `lib/win_minmax.c`.
- [LINUX-ECN] Linux, `include/net/inet_ecn.h`.
- [LINUX-DUALPI2] Linux, `net/sched/sch_dualpi2.c`.
- [LINUX-DCCP-RM] Linux commit `2a63dd0edf388802074f1d4d6b588a3b4c380688`, "net: Retire DCCP socket."

[RFC2119]: https://www.rfc-editor.org/rfc/rfc2119
[RFC8174]: https://www.rfc-editor.org/rfc/rfc8174
[RFC3168]: https://www.rfc-editor.org/rfc/rfc3168
[RFC3448]: https://www.rfc-editor.org/rfc/rfc3448
[RFC3649]: https://www.rfc-editor.org/rfc/rfc3649
[RFC4340]: https://www.rfc-editor.org/rfc/rfc4340
[RFC4342]: https://www.rfc-editor.org/rfc/rfc4342
[RFC4654]: https://www.rfc-editor.org/rfc/rfc4654
[RFC4828]: https://www.rfc-editor.org/rfc/rfc4828
[RFC5348]: https://www.rfc-editor.org/rfc/rfc5348
[RFC5622]: https://www.rfc-editor.org/rfc/rfc5622
[RFC6817]: https://www.rfc-editor.org/rfc/rfc6817
[RFC8085]: https://www.rfc-editor.org/rfc/rfc8085
[RFC8257]: https://www.rfc-editor.org/rfc/rfc8257
[RFC8298]: https://www.rfc-editor.org/rfc/rfc8298
[RFC8311]: https://www.rfc-editor.org/rfc/rfc8311
[RFC8312]: https://www.rfc-editor.org/rfc/rfc8312
[RFC8698]: https://www.rfc-editor.org/rfc/rfc8698
[RFC9330]: https://www.rfc-editor.org/rfc/rfc9330
[RFC9331]: https://www.rfc-editor.org/rfc/rfc9331
[RFC9332]: https://www.rfc-editor.org/rfc/rfc9332
[RFC9406]: https://www.rfc-editor.org/rfc/rfc9406
[RFC9438]: https://www.rfc-editor.org/rfc/rfc9438
[RFC9743]: https://www.rfc-editor.org/rfc/rfc9743
[BBR-DRAFT]: https://datatracker.ietf.org/doc/html/draft-ietf-ccwg-bbr-07
[GCC-DRAFT]: https://datatracker.ietf.org/doc/html/draft-ietf-rmcat-gcc-02
[SCREAMV2-DRAFT]: https://datatracker.ietf.org/doc/html/draft-ietf-ccwg-rfc8298bis-screamv2-03
[HTCP-DRAFT]: https://datatracker.ietf.org/doc/html/draft-leith-tcp-htcp-06
[LEITH-HTCP]: https://www.hamilton.ie/net/htcp3.pdf
[TCP7]: https://man7.org/linux/man-pages/man7/tcp.7.html
[TC-FQ]: https://man7.org/linux/man-pages/man8/tc-fq.8.html
[LWN-DCCP]: https://lwn.net/Articles/1017099/
[LINUX-TCP-H]: https://github.com/torvalds/linux/blob/master/include/net/tcp.h
[LINUX-TCP-CONG]: https://github.com/torvalds/linux/blob/master/net/ipv4/tcp_cong.c
[LINUX-CUBIC]: https://github.com/torvalds/linux/blob/master/net/ipv4/tcp_cubic.c
[LINUX-BBR]: https://github.com/torvalds/linux/blob/master/net/ipv4/tcp_bbr.c
[LINUX-HTCP]: https://github.com/torvalds/linux/blob/master/net/ipv4/tcp_htcp.c
[LINUX-HSTCP]: https://github.com/torvalds/linux/blob/master/net/ipv4/tcp_highspeed.c
[LINUX-FQ]: https://github.com/torvalds/linux/blob/master/net/sched/sch_fq.c
[LINUX-MINMAX]: https://github.com/torvalds/linux/blob/master/lib/win_minmax.c
[LINUX-ECN]: https://github.com/torvalds/linux/blob/master/include/net/inet_ecn.h
[LINUX-DUALPI2]: https://github.com/torvalds/linux/blob/master/net/sched/sch_dualpi2.c
[LINUX-DCCP-RM]: https://github.com/torvalds/linux/commit/2a63dd0edf388802074f1d4d6b588a3b4c380688
