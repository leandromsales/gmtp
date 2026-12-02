# Pluggable congestion control for GMTP: CCID framework and algorithms

| | |
| --- | --- |
| Issue | [#47](https://github.com/leandromsales/gmtp/issues/47) (parent epic [#37](https://github.com/leandromsales/gmtp/issues/37)) |
| Status | Draft 1, for GMTP-CTO implementation and GMTP-REV review |
| Baseline | `main` at `1ac4a244f` (portable `core/` of #61, IPv6 of #63, HAL contract 0.2 of ADR-0001) |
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
2. **GMTP-UCC**, on the unicast legs between server and relay and between relays. The relay advertises a rate in the `transm_r` field of ACK and REGISTER_REPLY, and the upstream sender paces to `min(tx_max_rate, transm_r)`.

This document makes the controller of each leg pluggable. A **CCID** names the algorithm that turns congestion signals (loss, delay, ECN marks, delivery rate) into an allowed sending rate for one leg of one flow.

### 1.2 Goals

1. **G1, backward compatibility.** A GMTP node built from this specification and left at its defaults sends exactly the bytes that the current code sends, and interoperates with every deployed GMTP v1 node. CCID-0 is the current behaviour, bit for bit (Section 5.1). A peer that does not understand the new signalling is treated as CCID-0.
2. **G2, one implementation.** Every controller is written once in `core/`, in freestanding C11 that passes the hygiene rules R1 to R9 of ADR-0001 (`docs/architecture/multi-os.md`, Section 9): no floating point, no 64-bit `/` or `%` (64-bit division only through `gmtp_hal_div64_u64()`), no writable global or static data, no dynamic allocation on the per-packet path, no dependency on `net/ipv4/tcp_*`.
3. **G3, coverage of live media.** The set of controllers covers the regimes a live service meets: the legacy GMTP controller, a smooth TCP-friendly equation-based controller, a high-speed loss-based controller, a model-based pacing controller and a delay-based, L4S-capable low-latency controller (Section 3).
4. **G4, selection at socket creation.** The application chooses the controller before the connection starts: `setsockopt()` before `connect()`/`listen()` in the Linux kernel, a session configuration in `libgmtp`, a configuration key in `relayd` (Section 7).
5. **G5, specified like an IETF congestion controller.** Each CCID states its source, its parameters and its expected behaviour against standard TCP, following the guidelines of [RFC9743] (BCP 133) for specifying new congestion control algorithms, so that the benchmark of Section 11 can test those claims.
6. **G6, measurable.** Every controller exports the same telemetry, aligned with the Prometheus metrics of `relayd` (#65), so that the comparison of Section 11 uses one instrument.

### 1.3 Non-goals

1. Changing the 36-octet GMTP v1 fixed header or the layout of any existing packet type. The new signalling lives in a header extension (native GMTP) and in a shim option (GMTP over UDP), Section 8.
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
| #62 | `docs/spec/gmtp-over-udp.md` defines the shim options. Section 8.4 reserves option type `0x85` |
| #64, #65 | `libgmtp` and `relayd` consume the framework through `core/`. Sections 7.2 and 7.3 define their configuration |
| #71 | The Linux kernel module moves onto `core/`. Until then, the kernel adapter of Section 7.1 calls the core controllers from `gmtp/common/net/gmtp` |
| #40, #44, #45 | Benchmark baselines, fairness rules and overhead instrumentation used in Section 11 |

## 2. What GMTP runs today

This section records the current behaviour that CCID-0 must keep. References are to `main` at `1ac4a244f`.

### 2.1 Reporter (receiver side of GMTP-MCC)

`mcc_rx_send_feedback()` in `gmtp/common/net/gmtp/mcc/mcc_input.c`:

1. RTT average: `rx_avg_rtt = rtt_ewma(rx_avg_rtt, rx_rtt * 1000, 900)`, where `rtt_ewma(avg, new, w) = avg ? (w*avg + (1000-w)*new)/1000 : new` (`gmtp/host/net/gmtp/gmtp.h`). The average is in microseconds; the sample has whole-millisecond resolution.
2. Receive rate: `rx_x_recv = rx_bytes_recv * 10^6 / delta_us` (`scaled_div32`), measured since the last feedback.
3. Loss event rate: `p = mcc_invert_loss_event_rate(rx_pinv)`, in parts per million, at least 100 ppm (`GMTP_MCC_SMALLEST_P`) once a loss was seen.
4. Rate: if `p > 0`, `rx_max_rate = mcc_calc_x(s, rx_avg_rtt, p)`; otherwise `rx_max_rate = 0xFFFFFFFF` ("no limit").
5. The reporter sends FEEDBACK with `transm_r = rx_max_rate` (`output.c:126`).

`mcc_calc_x(s, R, p)` (`core/cc/mcc/mcc_equation.c`, adapted from the Linux DCCP lookup) returns `s * 10^12 / (R * f(p))` bytes per second, where `f(p) * 10^6` is read from a 500 x 2 table of the simplified TFRC function `f(p) = sqrt(2p/3) + 12 * sqrt(3p/8) * p * (1 + 32 p^2)`, the equation of [RFC5348] Section 3.1 with `t_RTO = 4R` and `b = 1`.

### 2.2 Relay (GMTP-MCC aggregation and GMTP-UCC)

1. For every FEEDBACK with `transm_r > 0`: `nfeedbacks++`, `sum_feedbacks += transm_r` (both `unsigned int`), and `clients_rtt = rtt_ewma(clients_rtt, now_ms - orig_tstamp, 900)` (`gmtp-inter/input-inter.c:597-603`).
2. Every `4 * (server_rtt + clients_rtt)` ms (`gmtp_mcc_interval()`), `mcc_timer_callback()` (`gmtp-inter/mcc-inter.c`) sets `required_tx = round(sum_feedbacks / nfeedbacks)` if reports arrived, else `required_tx / 2`, with a floor of `round(transm_r / 8)`, then clears the sums. The relay delays forwarded DATA so that the leg does not exceed `required_tx` (`gmtp_inter_mcc_delay()`).
3. GMTP-UCC: `gmtp_ucc_equation()` (`gmtp-inter/ucc.c`) computes the RCP update but sets `delta = 0`, so the per-relay rate `ucc_rx` stays at its initial 10 % of a constant `capacity` of 125 000 000 B/s (#47 comment of 22 Nov 2026, Section 3). The relay advertises `transm_r = min(ucc_rx, rcv_tx_rate)` in ACK and REGISTER_REPLY (`gmtp-inter/build.c:572, 637`).
4. `ucc_type` is a 2-bit field of REGISTER_REPLY and ROUTE_NOTIFY: `GMTP_DELAY_UCC` (0, default) or `GMTP_MEDIA_ADAPT_UCC` (1).

Two properties of the mean in item 2 matter for the design. A reporter that saw no loss reports `0xFFFFFFFF`, and adding it to a 32-bit `sum_feedbacks` wraps. And a mean lets one congested receiver be outvoted by uncongested ones. CCID-0 keeps both (bit-for-bit rule); CCIDs 1 to 4 aggregate by minimum (Section 9).

### 2.3 Server

On ACK or FEEDBACK (`input.c:629-658`): `new_tx = transm_r`, floored at `round(tx_media_rate / 4)`, and `tx_ucc_rate = min(tx_max_rate, new_tx)`. `gmtp_flush_write_queue()` (`output.c`) paces with a jiffies-based token bucket.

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
4. **GCC delay controller as a whole [GCC-DRAFT].** Its Kalman arrival-time filter and adaptive threshold need per-packet arrival processing at the receiver and per-frame grouping; CCID-4 uses its loss-based controller (Section 5.5.4) and leaves the arrival filter as an option for a later revision. The GCC draft expired in January 2017.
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

Every leg runs one CCID instance per flow. Different legs of the same flow MAY run different CCIDs (Section 8.5). The allowed rate of a leg is propagated upstream exactly as today: a relay advertises `transm_r = min(rate allowed on its downstream legs, its own upstream limits)`, so the rate of the source is the minimum along the tree.

A CCID has two halves, as DCCP CCIDs have a sender half and a receiver half ([RFC4340] Section 10):

1. **TX half**, at the CC sender: turns feedback samples into an allowed rate and a pacing rate.
2. **RX half**, at the CC receiver: observes DATA packets (sequence number, the DATA `tstamp`, arrival time, ECN codepoint) and produces feedback samples.

### 4.2 Feedback sample

The RX half produces, and the TX half consumes, a `struct gmtp_cc_fb` (Section 6.2). Its wire form is the FEEDBACK element of Section 8.3. It carries, per feedback interval:

1. `interval_us`, the measurement interval;
2. `recv_rate`, the receive (delivery) rate in bytes per second, 64-bit;
3. `loss_event_rate_ppm`, the TFRC loss event rate `p` of [RFC5348] Section 5, scaled by 10^6;
4. `recv_pkts`, `lost_pkts`, raw counts in the interval;
5. `ce_pkts`, the number of CE-marked packets in the interval (0 when ECN is not available);
6. `qdelay_us`, the queueing-delay estimate: one-way delay minus the base delay (Section 4.4);
7. `owd_trend`, the signed change of the queueing delay per second, in microseconds per second;
8. `flags`: new loss event since the previous sample, application-limited, ECN valid, delay valid;
9. `rtt_us`, measured by the TX half from the echoed timestamp (not carried in the element).

A legacy reporter only sends `transm_r`. The framework converts its FEEDBACK into a sample with `flags = GMTP_CC_FB_LEGACY` and `legacy_rate = transm_r`; every CCID MUST accept such samples as an upper bound on the rate of that receiver (Section 9.3).

### 4.3 Timestamps and RTT

GMTP v1 timestamps (`tstamp`, `orig_tstamp`) are 32-bit milliseconds (`gmtp_hal_now_ms32()`). RTT samples therefore have 1 ms resolution, which is adequate for the delay targets used below (10 ms and above) but coarse for BBR's minimum RTT on LAN paths shorter than 1 ms. This document does not change DATA packets (Section 8.1). A finer timestamp is an open question (Section 14).

### 4.4 One-way delay and base delay

The RX half computes for each DATA packet `d_fwd = (rx_ms32 - tstamp) mod 2^32`, read as a signed 32-bit value. It contains the unknown offset between the sender and receiver clocks, which cancels in `d_fwd - d_base`. The base delay `d_base` is the minimum of `d_fwd` over the last 10 one-minute intervals, kept as 10 per-minute minima: the `BASE_HISTORY = 10` rule of LEDBAT ([RFC6817] Section 2.4.2), whose queue-delay estimate SCReAM also uses ([RFC8298], [SCREAMV2-DRAFT]). NADA describes the same estimator ([RFC8698] Section 6). `qdelay = d_fwd - d_base`, never negative.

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
3. `gmtp_cc_muldiv64(uint64_t a, uint64_t b, uint64_t c)` returns `floor(a * b / c)`: `q = a / c` and `r = a - q * c` through `gmtp_hal_div64_u64()`, then `q * b + r * b / c`, with saturation; no `%` operator.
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

1. **RX half (reporter):** exactly Section 2.1: TFRC loss history of the kernel MCC code, `rtt_ewma(..., 900)`, `mcc_calc_x()`, `0xFFFFFFFF` when no loss was seen, FEEDBACK with `transm_r` only. No FEEDBACK element of Section 8.3 is ever sent.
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
3. **Receive rate** `X_recv` over the last feedback interval, 64-bit.
4. **Feedback** at least once per RTT and immediately on a new loss event ([RFC5348] Section 6.2), as the FEEDBACK element of Section 8.3 with `loss_event_rate_ppm` and `recv_rate`. For backward compatibility the legacy `transm_r` field of the same FEEDBACK packet carries the rate computed by the receiver with the same equation, saturated to 32 bits, so that a CCID-0 relay upstream of a CCID-1 reporter still sees a sensible value.

#### 5.2.2 TX half

1. **Equation** ([RFC5348] Section 3.1): `X_Bps = s / (R * (sqrt(2*b*p/3) + 12 * sqrt(3*b*p/8) * p * (1 + 32*p^2)))` with `b = 1` and `t_RTO = 4R`. The implementation reuses `gmtp_mcc_calc_x()` (`core/cc/mcc/mcc_equation.c`), extended to return `uint64_t` and to take `R` in microseconds; its `const` lookup table already encodes the denominator in ppm steps.
2. **TFRC-SP segment size** ([RFC4828] Sections 3 and 4.2): the equation is evaluated with the nominal segment size `s = 1460` bytes **[source]** and the result is reduced by the header overhead: `X = X_nominal * s_true / (s_true + H)` with `H = 40` bytes **[source]**, where `s_true` is the average payload size of the flow. GMTP's own header overhead (36 octets of fixed header plus the variable part, plus 8 octets of UDP over GMTP-UDP) is at least the `H` of the RFC, so the RFC value is kept. The nominal segment size SHOULD be reduced to the path MSS when it is known to be smaller ([RFC4828] Section 3).
3. **Minimum interval** ([RFC4828] Section 4.3, [RFC5622] Section 5): TFRC-SP limits the sender to at most one packet per 10 ms. Parameter `min_interval_us` (default 0 = disabled **[GMTP choice]**, 10 000 to follow the RFC). With the default the controller follows the TFRC-SP loss rules but not this pacing limit; live video sends bursts of packets per frame and a 10 ms floor would cap a 1460-byte flow at 146 kB/s. Implementations MUST report the configured value in the metrics so that a benchmark cell states which variant it ran.
4. **Rate update** ([RFC5348] Section 4.3): `X = max(min(X_Bps, recv_limit), s / t_mbi)` with `t_mbi = 64 s` **[source]**, where `recv_limit` is `2 * X_recv` (or the maximum of the receive-rate set while data-limited, Section 4.4 of the RFC).
5. **Initial rate** ([RFC5348] Section 4.2): `W_init / R` with `W_init = min(4*s, max(2*s, 4380))` bytes, before the first feedback; slow start doubles up to `2 * X_recv` until the first loss.
6. **No-feedback timer** ([RFC5348] Section 4.4): expires after `max(4R, 2*s/X)`; on expiry the allowed rate is halved (never below `s / t_mbi`).
7. **Multicast leg, limiting receiver** (after [RFC4654] Section 3): the TX half keeps, per reporter slot (Section 9), the most recent `(p, R, X_recv)` and computes for each the equation rate; the rate of the leg is the minimum over reporters whose last report is younger than the no-feedback interval. The reporter with the minimum is the leg's *current limiting receiver* (CLR) and is exported in the metrics. The TFMCC feedback suppression is not needed because GMTP already limits feedback to the elected reporters.
8. **Unicast legs.** The TX half of a relay or server on a unicast leg uses the same equation with the downstream end's samples.

#### 5.2.3 Parameters

`min_interval_us` (0), `s_nominal` (1460), `header_h` (40), `tfrc_n` (8, fixed), `ndupack` (3, fixed), `t_mbi_s` (64), `fb_interval_ms` (0 = once per RTT).

### 5.3 CCID-2: `cubic`

**Source.** CUBIC [RFC9438] (obsoletes [RFC8312]), HyStart++ [RFC9406] for slow start. CUBIC is defined on a congestion window clocked by ACKs; GMTP has periodic feedback, so CCID-2 runs CUBIC on a **virtual window** and converts it to a rate.

#### 5.3.1 Virtual window

`W = X * R / s` segments (Q10), with `X` the allowed rate, `R` the smoothed RTT and `s` the mean packet size; the rate is recovered as `X = W * s / R`. Each feedback sample is one integration step of duration `t_step = interval_us`.

#### 5.3.2 Window growth ([RFC9438] Section 4)

1. Constants: `C = 0.4` **[source]** (Q10: 410), `beta_cubic = 0.7` **[source]** (Q16: 45875), `alpha_cubic = 3 * (1 - beta_cubic) / (1 + beta_cubic)` (Q16: 34696).
2. On a congestion event: `W_max = W` (with fast convergence ([RFC9438] Section 4.7): if `W < W_max_prev`, `W_max = W * (1 + beta_cubic) / 2`), then `W = max(W * beta_cubic, 2)`; `K = cbrt((W_max - W) / C)` computed with `gmtp_cc_icbrt64()` on the window in Q10 and time in units of 2^-10 s.
3. Growth: target `W_cubic(t) = C * (t - K)^3 + W_max`, with `t` the time since the event plus one RTT (as in [RFC9438] Section 4.2). The time offset `|t - K|` is clamped to 2^17 time units (128 s) before cubing so that the product fits in 64 bits **[GMTP choice]**. The target is clamped to `[W, 1.5 * W]` ([RFC9438] Section 4.2).
4. Reno-friendly region ([RFC9438] Section 4.3): `W_est += alpha_cubic * segments_delivered / W` per step, using `recv_rate * t_step / s` as the segment count; if `W_cubic < W_est`, `W = W_est`.
5. One step per feedback: `W` moves toward the target by the amount the RFC would add over the ACKs of `t_step` (`(target - W) / W` per segment), integrated over the delivered segments.

#### 5.3.3 Congestion events and slow start

1. A congestion event is a feedback with a new loss event, or with `ce_pkts > 0` when ECN is negotiated (classic ECN response, [RFC3168]). At most one reduction per RTT.
2. Slow start ([RFC9438] Section 4.10) uses HyStart++ ([RFC9406]) on the RTT samples of the feedback: the delay-increase test over rounds and the Conservative Slow Start phase. Rounds are one RTT of feedback.
3. No-feedback timer as CCID-1 item 5.2.2.6.
4. On the multicast leg the virtual window is computed from the minimum-rate reporter (Section 9.2); per-reporter state is not kept beyond the slot table.

#### 5.3.4 Parameters

`cubic_c_q10` (410), `cubic_beta_q16` (45875), `fast_convergence` (1), `hystart` (1).

### 5.4 CCID-3: `bbr`

**Source.** BBR, [BBR-DRAFT] (draft-ietf-ccwg-bbr-07, 2 November 2026, intended status Experimental). The Linux implementation `net/ipv4/tcp_bbr.c` is BBRv1 and is cited only for the shape of the code; CCID-3 follows the draft. BBR is already rate-based (its main output is a pacing rate), so the mapping to GMTP is direct; its congestion window becomes an in-flight bound that GMTP can only enforce approximately (item 5.4.4).

#### 5.4.1 Model inputs from feedback

1. **Delivery rate sample:** `recv_rate` of each FEEDBACK element. The sample is marked application-limited when the sender was not sending at its pacing rate during the interval (the sender's own `app_limited` flag, set when the media queue was empty; [BBR-DRAFT] delivery-rate sampling).
2. **`BBR.max_bw`:** windowed maximum of non-application-limited samples (and of application-limited samples larger than the current maximum) over `MaxBwFilterLen = 2` ProbeBW cycles **[source]**, with `gmtp_cc_minmax_*`.
3. **`BBR.min_rtt`:** windowed minimum of RTT samples over `MinRTTFilterLen = 10 s` **[source]**.
4. **Loss rate per round:** `lost_pkts / (recv_pkts + lost_pkts)` per round trip of feedback; `LossThresh = 2 %` **[source]**.
5. **ECN:** when negotiated, `ce_pkts / recv_pkts` per round is treated as a congestion signal with the same threshold; the draft's ECN handling is followed where it specifies it, and is otherwise an open question (Section 14).

#### 5.4.2 State machine (rate domain)

| State | Pacing gain (Q16) | Exit condition | Source |
| --- | --- | --- | --- |
| Startup | `StartupPacingGain = 2.77` (181535) | Full bandwidth reached: `max_bw` grew by less than 25 % (`1.25`) for 3 consecutive rounds, or loss rate above `LossThresh` | [BBR-DRAFT] |
| Drain | `DrainPacingGain = 0.5` (32768) | Estimated queue drained (in-flight estimate at or below the BDP) | [BBR-DRAFT] |
| ProbeBW_DOWN | 0.90 (58982) | Queue drained and headroom reached | [BBR-DRAFT] |
| ProbeBW_CRUISE | 1.0 | Probe wait elapsed: `bw_probe_wait = 2 + random(0..1)` s (or the Reno-coexistence bound of the draft) | [BBR-DRAFT] |
| ProbeBW_REFILL | 1.0 | One round | [BBR-DRAFT] |
| ProbeBW_UP | 1.25 (81920) | Loss or inflight above the bound, or the probe filled the pipe | [BBR-DRAFT] |
| ProbeRTT | rate reduced to `ProbeRTTCwndGain = 0.5` (32768) of the BDP rate | `ProbeRTTDuration = 200 ms` **[source]** and one round | [BBR-DRAFT] and item 5.4.3 |

1. **Pacing rate:** `pacing_gain * max_bw * (100 - PacingMarginPercent) / 100` with `PacingMarginPercent = 1` **[source]**, computed as `gmtp_cc_mul_q16(gmtp_cc_mul_q16(max_bw, pacing_gain), 64881)`.
2. **Loss response:** on a round whose loss rate exceeds `LossThresh`, the in-flight bound is reduced by `Beta = 0.7` **[source]** and cruising keeps `Headroom = 0.15` **[source]** below it, as the draft's `inflight_longterm` / `inflight_shortterm` bounds; in the rate domain the bound becomes a rate cap `bound_bytes / min_rtt`.
3. **Advertised rate:** a relay running CCID-3 on its downstream leg advertises upstream `transm_r = min(bound rate, max_bw)`, not the probing pacing rate, so that a probe on one leg does not ripple up the tree.

#### 5.4.3 Probing on a multicast tree

1. **Synchronised probing.** On the multicast leg all reporters share the same data, so ProbeBW_UP probes for all of them at once; the leg's `max_bw` is the minimum over reporters of their windowed maxima (Section 9.2).
2. **Relay chains.** A relay MUST NOT start ProbeBW_UP on its downstream leg while its upstream leg is application-limited by its own advertised rate; it then probes only within the rate it already receives (the media rate is the ceiling). This keeps probes local to the bottleneck leg **[GMTP choice]**.
3. **ProbeRTT.** Parameter `probe_rtt`: `0 = draft` (enter ProbeRTT when `min_rtt` was not refreshed for `MinRTTFilterLen`, as specified) or `1 = passive` (no rate reduction; `min_rtt` is refreshed from the RTT samples of all reporters and from idle periods of the media) **[GMTP choice]**. Passive mode avoids a 200 ms dip in a live stream for all receivers of a group; it departs from the draft and the metrics MUST report it. Default: `0` (draft), until the benchmark of Section 11 shows the cost.

#### 5.4.4 In-flight bound

GMTP does not acknowledge every packet, so in-flight data is estimated as `sent_bytes - (recv_rate * interval)` between feedbacks, reset at each feedback. The estimate is used only for the Drain exit and the ProbeBW_UP exit; when no estimate is available the rate rules apply alone.

#### 5.4.5 Parameters

`bbr_startup_gain_q16` (181535), `bbr_loss_thresh_ppm` (20000), `bbr_beta_q16` (45875), `bbr_headroom_q16` (9830, i.e. 0.15), `probe_rtt` (0).

### 5.5 CCID-4: `lowlat` (delay-based, L4S-capable)

**Sources.** NADA [RFC8698] for the rate law; the loss-based controller of GCC [GCC-DRAFT] as a safety bound; the L4S response of SCReAMv2 [SCREAMV2-DRAFT] and DCTCP [RFC8257] on ECT(1) [RFC9331]; base delay as LEDBAT [RFC6817]. CCID-4 is a composite designed for GMTP. Each element follows its source; the composition is a **[GMTP choice]** to be validated by Section 11.

#### 5.5.1 RX half

1. **Queueing delay** `d_queue` as Section 4.4, filtered with a minimum over `DFILT = 120 ms` **[source: RFC8698]**.
2. **Loss ratio** `p_loss` and **marking ratio** `p_mark` (CE among ECT packets) over the observation window `LOGWIN = 500 ms` **[source]**.
3. **Ramp-up mode** `rmode = 0` when there was no loss within `LOGWIN` and `d_queue < QEPS = 10 ms` **[source]** for every sample within `LOGWIN`; otherwise `rmode = 1` ([RFC8698] Section 4.2).
4. **Aggregate congestion signal** ([RFC8698] Equations 1 and 2): `d_tilde = d_queue` if `d_queue < QTH`, else `QTH * exp(-LAMBDA * (d_queue - QTH) / QTH)`, applied only while the last loss is within `loss_exp = MULTILOSS * loss_int` packets; then `x_curr = d_tilde + DMARK * (p_mark / PMRREF)^2 + DLOSS * (p_loss / PLRREF)^2`. Constants **[source]**: `QTH = 50 ms`, `LAMBDA = 0.5`, `MULTILOSS = 7.0`, `DMARK = 2 ms`, `PMRREF = 0.01`, `DLOSS = 10 ms`, `PLRREF = 0.01`. The exponential uses `gmtp_cc_exp_neg_q16()`; ratios are in ppm and squared in 64-bit.
5. **Classic ECN.** With `ecn = 1` (classic) the sender marks ECT(0) and every CE is counted as loss in `p_loss`, the response of [RFC3168]. Only with `ecn = 2` (L4S) does the sender mark ECT(1) and a CE count as an L4S mark (item 5.5.3); [RFC9331] Section 4.3 requires a Scalable response for ECT(1) and a safe fallback when a classic ECN bottleneck is detected, which the loss bound of item 5.5.4 and the delay term provide.
6. **Feedback interval:** `min(RTT, DELTA)` with `DELTA = 100 ms` **[source]**, carried in the FEEDBACK element (`qdelay_us = x_curr` with flag `NADA_X`, `owd_trend`, `ce_pkts`, `loss_event_rate_ppm`, `recv_rate`, and `rmode` in the flags).

#### 5.5.2 TX half: NADA rate law ([RFC8698] Section 4.3)

1. Initial `r_ref = RMIN`.
2. **Accelerated ramp-up** (`rmode = 0`): `gamma = min(GAMMA_MAX, QBOUND / (rtt + DELTA + DFILT))` and `r_ref = max(r_ref, (1 + gamma) * r_recv)` (Equations 3 and 4), with `GAMMA_MAX = 0.5` and `QBOUND = 50 ms` **[source]**.
3. **Gradual update** (`rmode = 1`): `x_offset = x_curr - PRIO * XREF * RMAX / r_ref`, `x_diff = x_curr - x_prev`, `r_ref = r_ref - KAPPA * (delta / TAU) * (x_offset / TAU) * r_ref - KAPPA * ETA * (x_diff / TAU) * r_ref` (Equations 5 to 7), with `PRIO = 1.0`, `XREF = 10 ms`, `KAPPA = 0.5`, `ETA = 2.0`, `TAU = 500 ms` **[source]** and `delta` the measured feedback interval. Evaluated in signed 64-bit microseconds with `gmtp_cc_muldiv64()`.
4. **Clipping** (Equations 8 and 9): `RMIN <= r_ref <= RMAX`. The RFC's defaults are `RMIN = 150 kbps` and `RMAX = 1.5 Mbps` **[source]**; for GMTP, `RMIN` and `RMAX` default to the flow's `media_rate / 4` (the CCID-0 server floor) and `max_tx_rate` (or `4 * media_rate` when unset) **[GMTP choice]**, because live media rates span far beyond 1.5 Mbps.
5. The NADA sender-side rate shaping buffer ([RFC8698] Section 4.4) is not used; GMTP's send queue and pacer play that role.

#### 5.5.3 L4S response (when ECT(1) is negotiated)

1. The sender marks DATA ECT(1) (`GMTP_HAL_TX_F_ECN`, Section 6.8).
2. Per RTT, `alpha = (1 - g) * alpha + g * F` with `F = ce_pkts / recv_pkts` and `g = 1/16` **[source: RFC8257, SCREAMV2-DRAFT]**.
3. On any CE in an RTT: `r_ref = r_ref * (1 - alpha / 2)`, at most once per RTT (the DCTCP decrease of [RFC8257] Section 3.3 and the SCReAMv2 L4S backoff `l4s_alpha / 2`).
4. While L4S marks are being received the delay term uses `XREF` as is; the NADA marking penalty of item 5.5.1.4 is disabled (`DMARK = 0`) so that a mark is not counted twice **[GMTP choice]**.

#### 5.5.4 Loss bound (GCC loss-based controller, [GCC-DRAFT] Section 6)

The TX half keeps `A_s`, updated every feedback with the loss fraction `p` ([GCC-DRAFT] Section 6): `p > 0.10`: `A_s = A_s * (1 - 0.5 * p)`; `0.02 <= p <= 0.10`: unchanged; `p < 0.02`: `A_s = 1.05 * A_s`. The allowed rate is `min(r_ref, A_s)`. This bounds CCID-4 when competing loss-based flows keep the queue full and the delay warping of item 5.5.1.4 has discounted the delay signal.

#### 5.5.5 Multicast leg

Reporters compute `x_curr`; the relay takes, per Section 9.2, the reporter with the largest `x_curr` (equivalently the smallest equilibrium rate) as the controlling receiver and applies item 5.5.2 to its samples; `r_recv` is that reporter's receive rate. The loss bound uses the maximum `p` over reporters.

#### 5.5.6 Parameters

`nada_xref_us` (10000), `nada_rmin` (0 = media_rate/4), `nada_rmax` (0 = max_tx_rate), `nada_qth_us` (50000), `ecn` (0 = off, 1 = classic, 2 = L4S), `fb_interval_ms` (100).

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
#define GMTP_CC_MAX_PREF      8   /* CCIDs in an OFFER, Section 8.3 */

enum gmtp_cc_role { GMTP_CC_ROLE_TX = 0, GMTP_CC_ROLE_RX = 1 };
enum gmtp_cc_leg  { GMTP_CC_LEG_UNICAST = 0, GMTP_CC_LEG_MCAST = 1 };

#define GMTP_CC_FB_NEW_LOSS   (1u << 0)
#define GMTP_CC_FB_APP_LIMITED (1u << 1)
#define GMTP_CC_FB_ECN_VALID  (1u << 2)
#define GMTP_CC_FB_DELAY_VALID (1u << 3)
#define GMTP_CC_FB_RMODE      (1u << 4)  /* CCID-4: gradual mode */
#define GMTP_CC_FB_NADA_X     (1u << 5)  /* CCID-4: qdelay_us carries x_curr */
#define GMTP_CC_FB_LEGACY     (1u << 15) /* only legacy_rate is valid */

struct gmtp_cc_fb {                 /* one feedback sample, Section 4.2 */
	uint64_t recv_rate;            /* B/s */
	uint32_t interval_us;
	uint32_t rtt_us;               /* filled by the TX half */
	uint32_t loss_event_rate_ppm;
	uint32_t recv_pkts, lost_pkts, ce_pkts;
	uint32_t qdelay_us;
	int32_t  owd_trend;            /* us per s */
	uint32_t legacy_rate;          /* transm_r of the carrying packet */
	uint16_t flags;                /* GMTP_CC_FB_* */
	uint8_t  ccid;
	uint8_t  reporter;             /* slot index on a multicast leg */
};

struct gmtp_cc_params {             /* validated by ops->validate_params */
	uint32_t mask;                 /* which fields below are set */
	uint32_t fb_interval_ms;
	uint32_t min_interval_us;      /* CCID-1 */
	uint32_t s_nominal;            /* CCID-1 */
	uint32_t header_h;             /* CCID-1 */
	uint32_t t_mbi_s;              /* CCID-1 */
	uint32_t cubic_c_q10;          /* CCID-2 */
	uint32_t cubic_beta_q16;       /* CCID-2 */
	uint32_t flags;                /* fast_convergence, hystart, probe_rtt ... */
	uint32_t bbr_startup_gain_q16; /* CCID-3 */
	uint32_t bbr_loss_thresh_ppm;  /* CCID-3 */
	uint32_t bbr_headroom_q16;     /* CCID-3 */
	uint32_t nada_xref_us;         /* CCID-4 */
	uint32_t nada_qth_us;          /* CCID-4 */
	uint64_t rate_min, rate_max;   /* B/s; 0 = derived from the flow */
	uint8_t  ecn;                  /* 0 off, 1 classic, 2 L4S */
	uint8_t  ucc_mode;             /* CCID-0 */
	uint8_t  reserved[6];
};

struct gmtp_cc_metrics {            /* Section 6.7 */
	uint64_t allowed_rate, pacing_rate, recv_rate;
	uint32_t srtt_us, min_rtt_us, qdelay_us, loss_ppm;
	uint32_t ce_ppm, n_feedback, n_nofeedback, n_cong_events;
	uint8_t  ccid, state, limiting_reporter, reserved;
};

struct gmtp_cc_ctx {                /* passed to every callback */
	const struct gmtp_cc_ops *ops;
	const struct gmtp_cc_params *params;
	void *priv;                    /* ops->priv_size bytes, owned by the leg */
	uint64_t media_rate, max_tx_rate; /* B/s, from the flow */
	uint16_t mss;
	uint8_t  leg, role;            /* enum gmtp_cc_leg, enum gmtp_cc_role */
	uint8_t  n_reporters;
};
```

### 6.3 `struct gmtp_cc_ops`

```c
struct gmtp_cc_ops {
	uint16_t version;          /* GMTP_CC_OPS_VERSION */
	uint16_t size;             /* sizeof(struct gmtp_cc_ops) */
	uint8_t  ccid;
	uint8_t  flags;            /* GMTP_CC_OPS_F_NEEDS_ECN, _NEEDS_OWD, _MCAST_OK */
	const char *name;          /* "legacy", "tfrc-sp", "cubic", "bbr", "lowlat" */
	uint32_t tx_priv_size;     /* <= 256 */
	uint32_t rep_priv_size;    /* per reporter slot, <= 128 */
	uint32_t rx_priv_size;     /* <= 768 */

	int  (*validate_params)(const struct gmtp_cc_params *p);   /* GMTP_OK / GMTP_EINVAL */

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

	void (*get_metrics)(const struct gmtp_cc_ctx *c, struct gmtp_cc_metrics *m);
};
```

Rules:

1. **Atomic context.** Every callback runs in the caller's context (softirq in the Linux kernel, the event loop in `libgmtp`) with the flow lock held; it MUST NOT sleep, allocate or call the HAL except `gmtp_hal_div64_u64()` (through `gmtp_cc_div64()`). Time comes in as `now_ns`; callbacks do not read clocks.
2. **One timer per leg.** The framework owns one `gmtp_hal_timer_t` per leg, armed at `next_timer_ns()`; when it fires the framework calls `on_nofeedback()` (TX) or `fb_due()`/`build_fb()` (RX). CCIDs never own timers.
3. **Private state.** The framework provides `tx_priv_size + n_reporters * rep_priv_size` (TX) or `rx_priv_size` (RX) bytes, zeroed, in memory allocated when the flow is created (not on the per-packet path). Size bounds are checked at registration.
4. **Mandatory callbacks.** `validate_params`, `tx_init`, `on_feedback`, `on_nofeedback`, `rep_rate`, `pacing_rate`, `next_timer_ns`, `rx_init`, `on_data`, `fb_due`, `build_fb`, `get_metrics`. `rep_init` and `on_sent` are optional (NULL).
5. **Determinism.** Given the same sequence of calls and `now_ns` values, a CCID produces the same outputs on every port and in the kernel; the unit tests replay recorded call sequences.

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
			      bool cc_capable);                    /* slot or GMTP_ENOMEM */
void gmtp_cc_leg_reporter_del(struct gmtp_cc_leg_state *l, unsigned slot);
```

`struct gmtp_cc_leg_state` is embedded in the flow (`struct gmtp_flow` of `core/`, or `gmtp_sock` / relay entry in the kernel adapter until #71). The protocol code calls the leg API at the points listed in issue A (Section 13): DATA reception, FEEDBACK/ACK reception, transmission, the relay's MCC timer and the build of ACK/REGISTER_REPLY.

### 6.6 CCID-0 adapter

`ccid0/` is a thin adapter: its TX and RX halves call the existing legacy code paths and reproduce Section 2 bit for bit, including the 32-bit arithmetic. In the kernel, until #71 lands, CCID-0 keeps running the existing `gmtp/common/net/gmtp/mcc` and `gmtp-inter` code and the framework only selects whether a flow uses it or a core CCID.

### 6.7 Metrics

Every leg exports `struct gmtp_cc_metrics`. `relayd` (#65) exposes them as Prometheus metrics with labels `flow`, `ccid`, `leg` (`up`, `down`) and `role`: `gmtp_cc_allowed_rate_bytes`, `gmtp_cc_pacing_rate_bytes`, `gmtp_cc_recv_rate_bytes`, `gmtp_cc_srtt_seconds`, `gmtp_cc_min_rtt_seconds`, `gmtp_cc_qdelay_seconds`, `gmtp_cc_loss_ratio`, `gmtp_cc_ce_ratio`, `gmtp_cc_feedback_total`, `gmtp_cc_nofeedback_total`, `gmtp_cc_congestion_events_total`, `gmtp_cc_state` and `gmtp_cc_limiting_reporter`. The Linux adapter returns the same structure through `GMTP_SOCKOPT_CC_INFO` (Section 7.1).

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
| `GMTP_SOCKOPT_CC_INFO` | 17 | `struct gmtp_cc_info` (Section 6.7 metrics plus `ccid`, `ecn`) | Live metrics | Read-only (`-ENOPROTOOPT` on set) |

```c
/* include/uapi/linux/gmtp.h */
#define GMTP_CC_PREF_STRICT 0x80000000u  /* in gmtp_cc_params_user.flags */
struct gmtp_cc_params_user {
	__u32 struct_size;     /* sizeof, for extension */
	__u32 flags;           /* GMTP_CC_PREF_STRICT, CCID-specific flag bits */
	__u32 mask;            /* GMTP_CC_P_* bits: which fields are set */
	__u32 fb_interval_ms;
	__u32 min_interval_us, s_nominal, header_h, t_mbi_s;
	__u32 cubic_c_q10, cubic_beta_q16;
	__u32 bbr_startup_gain_q16, bbr_loss_thresh_ppm, bbr_headroom_q16;
	__u32 nada_xref_us, nada_qth_us;
	__u64 rate_min, rate_max;
	__u8  ecn, ucc_mode, reserved[6];
};
```

#### 7.1.2 When they may be set

1. The options may be set only while the socket is in `GMTP_CLOSED`, that is, before `connect()` (client, or server side of a relay leg) and before `listen()` (server). After that, `setsockopt()` returns `-EISCONN`.
2. `bind()` does not lock the options. A relay or server often binds early and decides the controller later from its configuration; there is no CCID state tied to the local address. **(Deviation from the #47 brief, which lists `bind()`; flagged for review.)**
3. A listening socket's options are inherited by every child socket created by `accept()`; the negotiated CCID of each child can differ (Section 8.5) and is read with `getsockopt(GMTP_SOCKOPT_CCID)` on the child.

#### 7.1.3 Errors

| Condition | Error |
| --- | --- |
| Socket not in `GMTP_CLOSED` | `-EISCONN` |
| CCID not registered | `-ENOENT` |
| CCID 128..254 and the caller lacks `CAP_NET_ADMIN` in the socket's network namespace, or the CCID is not in `net.gmtp.cc_allowed` | `-EPERM` |
| CCID 255, empty or too long list, duplicate entries, `optlen` too short, parameter outside its validated range (`ops->validate_params()`), unknown bits in `mask` | `-EINVAL` |
| `GMTP_SOCKOPT_CC_INFO` set | `-ENOPROTOOPT` |

#### 7.1.4 Defaults and sysctls

1. `net.gmtp.cc_default` (default `0`): the CCID used when the application sets nothing.
2. `net.gmtp.cc_allowed` (default `"0 1 2 3 4"`): CCIDs that unprivileged sockets may select; CCID-0 is always allowed and cannot be removed. Only `CAP_NET_ADMIN` may write either sysctl.
3. Unless `GMTP_CC_PREF_STRICT` is set, the kernel appends CCID-0 to the end of every preference list that lacks it, so that negotiation with a legacy peer always succeeds (Section 8.5).
4. With `GMTP_CC_PREF_STRICT`, if the peer selects nothing in the list (or does not answer with a SELECT), the socket sends RESET with the existing `GMTP_RESET_CODE_MANDATORY_ERROR` and `connect()` fails with `-EOPNOTSUPP` (or the error is reported on the next call for non-blocking sockets).

#### 7.1.5 Example

```c
int fd = socket(AF_INET, SOCK_GMTP, IPPROTO_GMTP);
uint8_t pref[] = { GMTP_CCID_LOWLAT, GMTP_CCID_TFRC_SP };   /* CCID-0 appended */
setsockopt(fd, SOL_GMTP, GMTP_SOCKOPT_FLOWNAME, flow, GMTP_FLOWNAME_LEN);
setsockopt(fd, SOL_GMTP, GMTP_SOCKOPT_CCID_PREF_LIST, pref, sizeof(pref));
struct gmtp_cc_params_user p = { .struct_size = sizeof(p), .mask = GMTP_CC_P_ECN,
				 .ecn = 2 };
setsockopt(fd, SOL_GMTP, GMTP_SOCKOPT_CC_PARAMS, &p, sizeof(p));
connect(fd, (struct sockaddr *)&srv, sizeof(srv));
int ccid; socklen_t l = sizeof(ccid);
getsockopt(fd, SOL_GMTP, GMTP_SOCKOPT_CCID, &ccid, &l);    /* 4, 1 or 0 */
```

### 7.2 `libgmtp`

`libgmtp` (#64, PR #136 at `24e15e1d`, not yet merged when this document was written; header `lib/libgmtp/include/gmtp/libgmtp.h`) exposes `gmtp_socket *gmtp_socket_new(gmtp_loop *loop)` and `gmtp_setsockopt()` with options `GMTP_SO_FLOWNAME` (1) to `GMTP_SO_UNICAST` (6). This document adds a configuration object passed at creation, so that the controller is fixed before the first packet:

```c
typedef struct gmtp_session_config {
	uint32_t struct_size;            /* sizeof(gmtp_session_config_t) */
	uint32_t version;                /* GMTP_SESSION_CONFIG_VERSION = 1 */
	uint8_t  ccid_pref[8];           /* GMTP_CCID_* in preference order */
	uint8_t  n_ccid_pref;            /* 0 = library default (CCID-0) */
	uint8_t  strict;                 /* as GMTP_CC_PREF_STRICT */
	uint8_t  ecn;                    /* 0 off, 1 classic, 2 L4S (needs TP_CAP_ECN) */
	uint8_t  reserved;
	const struct gmtp_cc_params *cc_params; /* NULL = defaults */
	uint64_t media_rate;             /* B/s, as GMTP_SOCKOPT_MEDIA_RATE */
	uint64_t max_tx_rate;            /* B/s, 0 = unlimited */
} gmtp_session_config_t;

void gmtp_session_config_init(gmtp_session_config_t *cfg);   /* fills defaults */
gmtp_socket *gmtp_socket_new_with_config(gmtp_loop *loop,
					   const gmtp_session_config_t *cfg,
					   int *err);
int gmtp_socket_get_ccid(const gmtp_socket *s);            /* negotiated, or -GMTP_ENOTCONN */
int gmtp_socket_get_cc_info(const gmtp_socket *s, struct gmtp_cc_metrics *out);
```

1. `gmtp_socket_new(loop)` keeps working and is equivalent to `gmtp_socket_new_with_config(loop, <defaults>, NULL)`.
2. `gmtp_setsockopt()` gains `GMTP_SO_CCID` (7), `GMTP_SO_CCID_PREF_LIST` (8) and `GMTP_SO_CC_PARAMS` (9), after the last existing `GMTP_SO_*` value (renumbered if #136 changes before it merges), with the same rules as Section 7.1.2 (`GMTP_EBUSY` once the socket has started connecting or listening, `GMTP_ENOENT` for an unknown or disallowed CCID, `GMTP_EINVAL` otherwise).
3. `struct_size` lets later versions add fields; a library MUST reject a `struct_size` smaller than version 1's and ignore trailing bytes it does not know only when they are zero.

### 7.3 `relayd`

`relayd` (#65) reads per-flow or global keys:

| Key | Meaning | Default |
| --- | --- | --- |
| `cc.up.prefer` | Preference list offered on the upstream leg (to the server or upstream relay) | `0` |
| `cc.down.prefer` | Preference list accepted on downstream legs (server priority, Section 8.5) | `0` |
| `cc.allowed` | CCIDs this relay may run | `0 1 2 3 4` |
| `cc.ecn` | `off`, `classic`, `l4s` | `off` |
| `cc.params` | `name=value` list mapped to `gmtp_cc_params` | empty |

## 8. Handshake negotiation and wire signalling

### 8.1 Principles

1. **Absent means CCID-0.** A node that receives no CC signalling from its neighbour on a leg runs CCID-0 on that leg. Every GMTP v1 node is therefore a valid CCID-0 peer, and no existing packet layout changes.
2. **Per hop.** Negotiation is between the two ends of one leg (Section 4.1). A relay negotiates its upstream leg and each downstream leg separately and never forwards CC elements across legs.
3. **Server priority.** As DCCP's CCID feature ([RFC4340] Sections 6.3.1 and 10), the upstream end (the CC sender: server or upstream relay) chooses: the first CCID in *its own* preference list that also appears in the downstream end's offer and is allowed locally. This keeps the choice with the node that pays for the bandwidth and lets a relay apply one policy to all its clients.
4. **Never in DATA.** CC elements are never carried in DATA or DATAACK: the native kernel computes the payload offset of DATA from the type and ignores `hdrlen` (`gmtp_data()`, note N10 of `gmtp-over-udp.md`), so an extension there would corrupt the media of every legacy receiver.
5. **Byte order.** All multi-octet fields of the new elements are in network byte order (big-endian), unlike the little-endian numeric fields of Profile 1 (`gmtp-over-udp.md`, note N1). The elements are new, so they follow the network-order convention of the shim options.

### 8.2 Elements

The same element encoding is carried in the native header extension (Section 8.3) and in the GMTP-UDP option (Section 8.4). Each element is `Kind (1 octet), Len (1 octet, total element length including Kind and Len), Value`, except PAD.

| Kind | Name | Len | Value | Allowed in |
| --- | --- | --- | --- | --- |
| 0 | PAD | (none, 1 octet) | none; fills to the container's alignment | anywhere (repeatable) |
| 1 | OFFER | 8 + N | Flags (1 octet: bit 0 = sender can do ECN, bits 7..1 = 0); N (1 octet, 1..8); Nonce (4 octets, random, non-zero); CCID list (N octets, preference order, no duplicates, never 255) | REQUEST, REGISTER |
| 2 | SELECT | 10 | CCID (1 octet); Flags (1 octet: bit 0 = ECN on, bit 1 = L4S (ECT(1)), bits 7..2 = 0); FB interval (2 octets, ms, 0 = once per RTT); Nonce (4 octets, copied from the OFFER) | REQUESTNOTIFY, REGISTER_REPLY, ROUTE_NOTIFY |
| 3 | FEEDBACK | 40 | See Section 8.2.1 | ACK, FEEDBACK; only after a successful SELECT on that leg |
| 4..127 | reserved | | A receiver MUST ignore an unknown element and skip `Len` octets | |
| 128..255 | experimental | | For experimental CCIDs; ignored when unknown | |

At most one OFFER and one SELECT per packet; FEEDBACK MAY appear once per packet. A malformed element (Len below its minimum, beyond the container, N outside 1..8, duplicate CCIDs, nonce 0, unknown flag bits set) makes the receiver ignore the whole container (not the packet) and count the event in a metric.

#### 8.2.1 FEEDBACK element

| Offset | Size | Field | Meaning (Section 4.2) |
| --- | --- | --- | --- |
| 0 | 1 | Kind = 3 | |
| 1 | 1 | Len = 40 | |
| 2 | 1 | CCID | CCID that produced the sample; MUST equal the selected CCID of the leg |
| 3 | 1 | Flags | bit 0 new loss event, bit 1 application-limited, bit 2 ECN counts valid, bit 3 delay valid, bit 4 `rmode` (CCID-4 gradual mode), bit 5 `qdelay_us` carries NADA `x_curr`, bits 7..6 = 0 |
| 4 | 4 | interval_us | Measurement interval |
| 8 | 8 | recv_rate | Bytes per second |
| 16 | 4 | loss_event_rate_ppm | TFRC `p` x 10^6 |
| 20 | 4 | recv_pkts | |
| 24 | 4 | lost_pkts | |
| 28 | 4 | ce_pkts | |
| 32 | 4 | qdelay_us | Queueing delay or `x_curr` |
| 36 | 4 | owd_trend | Signed, microseconds per second |

The legacy `transm_r` field of the carrying ACK or FEEDBACK packet keeps its CCID-0 meaning (a rate in bytes per second, Section 2), so that a legacy node that reads only the fixed header still gets a usable value.

### 8.3 Native GMTP: header extension

1. **Placement.** The extension starts right after the variable part of the type and, for REGISTER_REPLY and ROUTE_NOTIFY, after the relay list (`36 + variable_len(type) + 20 x nrelays`), and ends at `hdrlen`. The native kernel accepts `hdrlen` larger than the minimum (`gmtp_check_packet()`), and for control types the payload, if any, starts at `hdrlen`.
2. **Format.** `Magic 0xC7 (1 octet), ExtLen (1 octet: total extension length, a multiple of 4, 4..252), Version = 1 (1 octet), Reserved = 0 (1 octet)`, then elements, then PAD to `ExtLen`.
3. **Types.** Only REQUEST, REQUESTNOTIFY, REGISTER, REGISTER_REPLY, ROUTE_NOTIFY, ACK and FEEDBACK. Never DATA, DATAACK or any other type.
4. **Receive.** A receiver that finds `hdrlen` larger than the length its type defines, but no valid magic, version and `ExtLen` exactly filling the gap, MUST ignore the gap (as `gmtp-over-udp.md` Section 5.4 already requires) and treat the packet as carrying no CC signalling.
5. **Relay lists rewritten in transit.** `gmtp_add_relayid()` (`gmtp/host/net/gmtp/proto.c`) appends a relay entry at the *end* of the packet, after any extension, and adds 20 to `hdrlen`. Therefore:
   1. A CCID-capable relay that appends itself MUST first remove the extension, append its entry, and then add its own extension (if any) at the end, so that the list stays contiguous.
   2. A CCID-capable receiver of REGISTER_REPLY or ROUTE_NOTIFY that does not find the extension at `36 + variable_len + 20 x nrelays` MUST search the 20-octet slots `k = nrelays - 1 .. 0` for a valid extension of length `hdrlen - (36 + variable_len + 20 x nrelays)`; if found, a legacy relay appended itself after the extension: the receiver removes the extension from the list, ignores its SELECT (the leg towards that legacy relay is CCID-0) and repairs the list. If none is found, it treats the packet as carrying no CC signalling.
   3. A *legacy* node downstream of such a legacy relay would read the extension as a relay entry. To bound that risk, a node MUST NOT add an extension to REGISTER_REPLY or ROUTE_NOTIFY unless the OFFER it answers arrived in a REGISTER whose IP source is the node to which it sends the reply (the downstream end registered directly), and the configuration key `cc.native_reply_ext` (default on) allows it. Deployments that mix legacy relays on native paths SHOULD turn it off; the native unicast legs then stay CCID-0 while GMTP-UDP legs negotiate normally. Section 14 records this as an open question.
6. **Example** (REQUEST, no variable part, `hdrlen` 52, OFFER of CCIDs 3 and 0 with nonce `0x01020304`):

```
C7 10 01 00   magic, ExtLen 16, version 1, reserved
01 0A 00 02   OFFER, Len 10, flags 0 (no ECN), N 2
01 02 03 04   nonce
03 00 00 00   CCID 3, CCID 0, PAD, PAD
```

### 8.4 GMTP over UDP: option `0x85` "CC"

GMTP-UDP senders MUST NOT create a header extension (`gmtp-over-udp.md` Section 5.4), so over UDP the elements travel in a shim option:

1. **Type `0x85`** (skip bit set: a GMTP-UDP node that does not implement this document ignores it, rule O2). Not repeatable.
2. **Length** = 4 + total length of the elements (at most 255). **Value** = `Version = 1 (1 octet), Reserved = 0 (1 octet)`, then the elements. Elements MUST NOT cross the option's end.
3. **Allowed in (rule O5):** K=0 with inner type REQUEST, REQUESTNOTIFY, REGISTER, REGISTER_REPLY, ROUTE_NOTIFY, ACK or FEEDBACK; each element additionally obeys the "Allowed in" column of Section 8.2. Never with DATA or DATAACK; never with K=1.
4. **Per hop.** Like every shim option, `0x85` is not copied by a relay onto its other legs (`gmtp-over-udp.md` Section 7.4); relay lists in the inner packet are unaffected, so the native rules of Section 8.3 item 5 do not apply over UDP.
5. **Gateways** between native GMTP and GMTP-UDP (`gmtp-over-udp.md` Section 9) terminate CC negotiation on each side, as relays do.
6. **Example** (REQUEST over UDP offering CCIDs 4, 1, 0 with ECN, nonce `0x0A0B0C0D`):

```
85 0F 01 00            type 0x85, Length 15, version 1, reserved
01 0B 01 03            OFFER, Len 11, flags ECN, N 3
0A 0B 0C 0D            nonce
04 01 00               CCID 4, CCID 1, CCID 0
00                     PAD1 (shim alignment)
```

The amendments to `docs/spec/gmtp-over-udp.md` (a row for `0x85` in the option table of Section 4.3, rules O4 and O5, Section 6.6 and the gateway text of Section 9) are part of implementation issue A, not of this document's PR.

### 8.5 Procedure

1. **Offer.** A downstream end (client, or relay registering upstream) that has a preference list other than `{0}` adds an OFFER with its list (CCID-0 appended unless strict, Section 7.1.4) and a fresh random nonce to its REQUEST (client to relay or server) or REGISTER (relay to upstream).
2. **Select.** A CCID-capable upstream end that receives an OFFER chooses by server priority (Section 8.1 item 3) and answers with a SELECT carrying the same nonce in REQUESTNOTIFY (to a client), REGISTER_REPLY (to a registering relay) or ROUTE_NOTIFY. ECN is on only if both ends set the ECN flag and the local transport has `GMTP_HAL_TP_CAP_ECN`; L4S only if the selected CCID uses it and the configuration allows it.
3. **Nonce check.** The downstream end accepts a SELECT only when its nonce equals the nonce of its own outstanding OFFER and the CCID was in that OFFER. This rejects stale, replayed or off-path answers, and SELECT elements carried over from another packet by a relay that builds replies by copying received headers (the native `gmtp_inter_make_route_hdr()` builds ROUTE_NOTIFY from a REGISTER_REPLY; today it copies only up to the relay list and sets `hdrlen` exactly, so it drops any extension, but the check does not rely on that).
4. **Confirmation.** The upstream end runs CCID-0 until it receives the first FEEDBACK element of the selected CCID from that downstream end; only then does it switch the leg's TX half to the selected CCID. The downstream end sends that element in the ACK that completes the handshake and in every later ACK and FEEDBACK. If three consecutive ACK or FEEDBACK packets from the downstream end carry no such element, the leg stays CCID-0 for the lifetime of the connection. This also covers a legacy relay in the middle of a native path that forwards the OFFER but not the answers.
5. **No answer.** An OFFER answered without SELECT means the upstream end is legacy (or chose not to answer): the leg runs CCID-0. With `strict`, the downstream end sends RESET (`GMTP_RESET_CODE_MANDATORY_ERROR`) instead (Section 7.1.4).
6. **Mixed CCIDs.** Each leg runs the CCID it negotiated. A relay may run CCID-2 upstream and CCID-4 towards its clients; the upstream leg sees the relay's `transm_r`, which is the minimum of what its downstream legs allow (Section 4.1). The multicast leg has one CCID: a relay that serves clients on one channel selects one CCID for the whole leg, from the intersection of its preference list with each client's offer, and falls back to CCID-0 for the leg when a client cannot run it. Section 9.3 says how legacy reporters are folded in.
7. **Re-negotiation.** There is none. A CCID is fixed for the lifetime of a connection, as in DCCP.

## 9. Relay and multicast-tree aggregation

### 9.1 Reporter slots

On a multicast leg the TX half keeps up to `GMTP_CC_MAX_REPORTERS = 8` reporter slots **[GMTP choice]**, each with `rep_priv_size` bytes of CCID state, the last sample and its arrival time. A slot is created when the relay elects a reporter (ELECT_RESPONSE) and freed when the reporter leaves or times out. The number of reporters a relay elects is unchanged by this document; when it elects more than 8, the framework keeps the 8 with the lowest last-reported rate and treats the others as legacy caps (Section 9.3). A slot is *stale* when its last sample is older than the CCID's no-feedback interval.

### 9.2 Aggregation rule per CCID

CCID-0 keeps the mean of Section 2.2 (bit-for-bit rule). CCIDs 1 to 4 aggregate towards the most constrained receiver, following TFMCC's current limiting receiver [RFC4654]:

| CCID | Leg rate | Controlling reporter |
| --- | --- | --- |
| 0 | `round(sum_feedbacks / nfeedbacks)` every `4 x (server_rtt + clients_rtt)`, halved without reports, floor `transm_r / 8` | none (mean) |
| 1 | Minimum over non-stale slots of the TFRC rate of each slot (Section 5.2.2 item 7) | The slot with the minimum (CLR) |
| 2 | CUBIC on the samples of the slot whose `recv_rate` is lowest; a congestion event in any slot is a congestion event of the leg (at most one per RTT) | Lowest `recv_rate` |
| 3 | `max_bw` = minimum over slots of each slot's windowed maximum; `min_rtt` = minimum over slots; loss and CE rates per round = maximum over slots | Slot that sets `max_bw` |
| 4 | NADA on the slot with the largest `x_curr`; loss bound with the maximum loss fraction | Largest `x_curr` |

The controlling reporter is exported as `limiting_reporter` (Section 6.7). Switching the controlling reporter does not reset the controller state.

### 9.3 Legacy reporters and mixed trees

1. A FEEDBACK without a FEEDBACK element (a legacy reporter, or a CCID-capable reporter before confirmation) yields a sample with `GMTP_CC_FB_LEGACY` and `legacy_rate = transm_r` (Section 4.2).
2. For CCIDs 1 to 4 a legacy sample is an **upper bound**: the leg rate is `min(CCID rate, min over legacy samples younger than the no-feedback interval of legacy_rate)`. The value `0xFFFFFFFF` ("no loss seen") imposes no bound. Legacy samples never feed the CCID's model.
3. When it elects reporters, a relay SHOULD prefer clients that offered the leg's CCID (it knows from their REQUEST), so that the model is fed by capable reporters; when none is available the leg is effectively capped by the legacy rates.
4. **Upstream propagation.** Whatever the CCIDs, a relay advertises upstream `transm_r = min(rep_rate() of every downstream leg, its own configured limits)`, saturated to 32 bits, and in the FEEDBACK element of its upstream leg (if any) the samples measured on that upstream leg. The upstream leg's controller therefore reacts to its own path and is capped by the tree below it, which is the behaviour of today's `transm_r` chain.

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

1. **Math helpers:** `gmtp_cc_isqrt64`, `gmtp_cc_icbrt64` (exhaustive over boundaries `2^k - 1`, `2^k`, cubes and their neighbours, `UINT64_MAX`), `gmtp_cc_mul_q16` (saturation at `2^62`), `gmtp_cc_muldiv64`, `gmtp_cc_exp_neg_q16`, min/max filter window expiry.
2. **Wire:** every element of Section 8.2 encoded and decoded; the examples of Sections 8.3 and 8.4 as byte vectors; every malformed case of Section 8.2 (a negative vector each); the native relay-list repair of Section 8.3 item 5 with 0, 1 and 2 legacy appends; a GMTP-UDP datagram with option `0x85` fed to a parser that does not know it (must be ignored, rule O2).
3. **Negotiation:** offer/select matrices (capable/legacy on each side, strict and non-strict, ECN with and without `GMTP_HAL_TP_CAP_ECN`), nonce mismatch, confirmation timeout of Section 8.5 item 4.
4. **CCID-0 golden traces:** recorded `transm_r` sequences of Section 5.1 item 5, including the 32-bit wrap with a `0xFFFFFFFF` reporter.
5. **Per-CCID reference traces:** each CCID is replayed against a floating-point reference model written in Python from the cited source (kept in `tests/core/cc/ref/`), on synthetic feedback sequences (step changes of capacity, random loss 0.1 % to 10 %, RTT 1 ms to 500 ms, CE fractions, delay ramps).
6. **Hygiene:** `tests/ci/check-core-hygiene.sh` (R1 to R9) on all new files; a build with `-ffreestanding -nostdlib` and a 32-bit target (no `__udivdi3`).

### 11.2 Accuracy bounds for 11.1 item 5 [GMTP choice]

| Quantity | Bound against the floating-point model |
| --- | --- |
| TFRC equation rate (CCID-1) | 1 % relative, for `p` in [10^-4, 0.5] and RTT in [1 ms, 1 s] (the table step of `mcc_calc_x()` dominates) |
| CUBIC window after 1000 steps (CCID-2) | 0.5 % relative |
| BBR pacing rate and state sequence (CCID-3) | identical state sequence; 0.1 % relative rate |
| NADA `r_ref` after 1000 steps (CCID-4) | 1 % relative; `exp` table error below 0.1 % absolute |

### 11.3 Benchmark (with #37 and #40)

**Arms.** CCID-0, 1, 2, 3, 4 (and, as research cells only, experimental 128 HighSpeed TCP and 129 H-TCP), against TCP CUBIC and TCP BBR (Linux, iperf3-style bulk and a DASH-style rate-limited client) and against Media over QUIC relays (moq-rs, the baseline of #40).

**Scenarios.** The #37 set: A1/A2 (binary-tree fairness, convergence and scale), B1 (reduced GÉANT, flash crowd and churn), C1 to C4 (RTT and loss heterogeneity, pure flash crowd, relay-chain depth, asymmetric access); plus three cells that the CCIDs need:

1. **Bufferbloat:** a bottleneck with a 500 ms drop-tail buffer, alone and with one competing TCP CUBIC flow.
2. **L4S:** a DualPI2 bottleneck (Linux `sch_dualpi2`, [RFC9332]; coupling factor `k = 2` and classic target 15 ms, the RFC defaults) with CCID-4 in L4S mode against a classic TCP CUBIC flow, and ECN disabled on the path as a negative control.
3. **High bandwidth-delay:** a 1 Gbit/s, 150 ms RTT relay trunk carrying 20 flows.

**Metrics (from #37 and Section 6.7).** Per receiver: goodput, loss, one-way and queueing delay (median, p95, p99), stall count and duration at a 1 s and a 200 ms playout buffer, startup time; per tree: Jain fairness index between flows and against TCP, convergence time after a step, control overhead (#45), CPU per Gbit/s at the relay. Each cell runs at least 10 seeds; results are reported with 95 % confidence intervals.

**Hypotheses to test** (not results): CCID-1 and CCID-4 reduce stalls versus CCID-0 in C1 and C4; CCID-2 and CCID-3 raise trunk utilisation in the high-BDP cell; CCID-4 keeps queueing delay below 20 ms in the L4S cell while staying within a Jain index of 0.9 of a competing classic flow; CCID-3 with `probe_rtt = 1` removes ProbeRTT dips without raising queueing delay. Each hypothesis is accepted or rejected in the benchmark report; this document is then updated (Section 14).

## 12. Security considerations

1. **Negotiation tampering.** An on-path attacker can strip an OFFER or a SELECT and force CCID-0, which is no worse than today. The nonce of Section 8.5 item 3 stops blind off-path injection of SELECT elements, but not an on-path attacker; integrity of control packets is the job of the authentication work of the GMTP security issues, not of this document.
2. **Lying feedback.** A reporter can report a higher rate or a lower loss than it saw, as with any receiver-driven controller (TFRC has the same exposure, [RFC5348] Section 10). Minimum aggregation (Section 9.2) means a lying receiver cannot raise the rate above what the *other* reporters allow, only fail to lower it for itself; relays SHOULD cross-check reported `recv_rate` against the rate they actually sent and ignore samples above it. DCCP CCID 3 and 4 relied on ECN nonce verification ([RFC5622] Section 9); the ECN nonce (RFC 3540) was reclassified as Historic by [RFC8311], so this document does not use it, and the ECT(1) codepoint it used is the L4S identifier [RFC9331].
3. **Resource use.** Per-flow state is bounded by the sizes of Section 6.3; experimental CCIDs require `CAP_NET_ADMIN` (Section 7.1.3); a node that receives more than one OFFER per connection uses the first.
4. **Aggressive controllers.** CCID-2 and CCID-3 can take more than a TCP-friendly share on some paths; operators enable them through `cc_allowed`. TFRC-SP is Experimental ([RFC4828]) and BBR is an Experimental-track draft ([BBR-DRAFT]); the UDP guidelines ([RFC8085] Section 3.1) require congestion control for UDP traffic, which every CCID provides.
5. **Network privacy.** CC elements carry rates and delays of the path, already observable by on-path devices from packet timing; no identifiers are added.

## 13. Implementation plan

The work is split into six issues, children of #47 (and of the #37 epic through #47). Each issue cites this document by section.

| Issue | Title | Content | Depends on |
| --- | --- | --- | --- |
| A | CC framework, CCID-0 migration, socket options, `libgmtp` config and negotiation | Sections 6, 7, 8, 9 and 5.1; HAL 0.3 amendment of ADR-0001; amendments of `gmtp-over-udp.md` (option `0x85`); golden traces | #61, #64 (PR #136), #65 |
| B | CCID-1 `tfrc-sp` | Section 5.2; move loss history to `core/` | A |
| C | CCID-2 `cubic` | Section 5.3 | A |
| D | CCID-3 `bbr` | Section 5.4 | A |
| E | CCID-4 `lowlat` | Section 5.5; HAL 0.3 ECN in the UDP and kernel adapters | A |
| F | Comparative benchmark of CCIDs | Section 11.3, with #37 and #40 | B to E |

## 14. Open questions

1. **Timestamp resolution.** 1 ms timestamps limit BBR's `min_rtt` and CCID-4's delay estimate on short paths (Section 4.3). A microsecond timestamp element in ACK/FEEDBACK (not in DATA) could be added as element kind 4 after the benchmark.
2. **Native REGISTER_REPLY extension** (Section 8.3 item 5). Is the "direct registration" check enough, or should native unicast legs negotiate only over a new control type? Decision for GMTP-CTO and GMTP-REV.
3. **Default of `probe_rtt`** for CCID-3 (Section 5.4.3).
4. **CCID-1 minimum interval default** (Section 5.2.2 item 3).
5. **BBR and ECN** (Section 5.4.1 item 5): follow the draft as it evolves.
6. **Reporter slot count** (8) and the choice of the controlling reporter for CCID-2.
7. **CCID-4 composition:** whether to add the GCC arrival-time filter (Section 3.3 item 4) after the benchmark.
8. **Bind lock:** the #47 brief lists `bind()` among the calls after which the options are locked; Section 7.1.2 deliberately locks only at `connect()`/`listen()`. To confirm with Leandro.

## 15. References

All URLs were fetched on 2 December 2026 (HTTP 200). Linux sources are cited at the `master` branch of the mainline tree mirror on GitHub; the line numbers in Section 2 refer to this repository at `1ac4a244f`.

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
- [LEITH-HTCP] Leith, D. and R. Shorten, "H-TCP: TCP for high-speed and long-distance networks", Hamilton Institute.
- [TCP7] Linux man-pages, "tcp(7)".
- [TC-FQ] Linux man-pages (iproute2), "tc-fq(8)".
- [LWN-DCCP] LWN.net, "Removing DCCP", article 1017099.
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
