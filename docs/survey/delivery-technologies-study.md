# Study for #165: CDNs, ISP-embedded caches, QUIC/HTTP3, BGP anycast, MoQ and IP multicast against GMTP

**Status:** v1, 15 Dec 2026 (America/Maceio). Requested by Leandro on 5 Dec 2026. Feeds the survey (#50, taxonomy section, `docs/papers/survey/sections/taxonomy.tex`) and the comparative-evaluation epic (#37). Every source is listed in `verification-log.md` with its grade (A peer-reviewed/RFC/draft, B vendor or operator documentation, C press or community) and how it was checked. Figures from grade B and C are **reported by the source**, not measured by us. GMTP is treated as one more row, by the same criteria (Leandro's neutrality rule in #50).

## 1. Scope and method

1. Technologies from the issue: CDNs (Akamai, Cloudflare), ISP-embedded caches (Netflix Open Connect, Google Global Cache), QUIC/HTTP3 with LL-HLS and LL-DASH, BGP anycast, Media over QUIC (MoQ), IP multicast and AMT.
2. Method: web search, then every cited page or paper was opened and the quoted fact located in it; DOIs and RFC metadata were resolved on Crossref and rfc-editor.org (15 Dec 2026). Abstract-level reads are marked as such.
3. Not done: no measurement, no paid service, no contact with any vendor or ISP.

## 2. Findings in short

1. **Mega-event playback is HTTP segment delivery from CDN caches.** Netflix describes its live pipeline as 2-second segments from a cloud live origin, delivered by Open Connect with "18K+ servers in 6K+ locations" [S10, S11]. The two largest audiences found (more than 21 M simultaneous accesses on one YouTube stream, 29 Jun 2026; 59 M on Disney+ Hotstar, 19 Nov 2023) are press reports of HTTP-based platforms [S22, press in the manuscript bibliography]. No source found describes a mega-event delivered by multicast, MoQ or any network-layer relay.
2. **MoQ is real but not yet shown at mega-event playback scale.** MoQT is at draft-23 (2 Nov 2026), still a working-group document [S19]. Cloudflare announced a MoQ relay network in 330+ cities (22 Aug 2025) [S19b]; Meta uses MoQ for **ingest** on Instagram Live (12 Oct 2026) [S19c]; BEAM reports a production launch with sub-100 ms end-to-end latency (7 May 2026, vendor press release, self-reported) [S19d]. No public playback measurement at millions of concurrent viewers was found.
3. **ISP-embedded cache thresholds are not officially published.** Netflix's partner page says it "evaluate[s] the level of current Netflix traffic" and lists capacity and interconnection requirements, but gives no traffic number [S6]. Google's GGC page gives none either [S8]. The only numbers found are in a community wiki dated 25 Jun 2021 (Netflix 5 Gbps, Meta 5 Gbps, Globo 2 Gbps, Akamai 10 Gbps, Edgecast 10 Gbps, Azion 15 Gbps, Google "more than 20 Gbps" at the 95th percentile for at least 3 months) [S9], and a 2022 blog post that says Google's minimum was "greater than 3 Gbps" [S9b]. The two Google figures conflict, so **the issue's claim that thresholds exclude small ISPs can be said only qualitatively** until Leandro or an ISP contact confirms a current number (see section 7).
4. **Anycast is a request-routing tool with a measured cost.** In a Bing CDN study anycast directed about 20% of clients to a suboptimal front-end [S18a]; in a later study 35% of users of Microsoft's anycast CDN experienced some inflation [S18c]; in root DNS inflation affects more than 95% of users [S18c]. Anycast is also "naturally resilient to DDoS attacks" in the words of the 2015 abstract [S18a]. It selects a site; it does not replicate a live stream.
5. **IP multicast has existed since 1989 and is still not an interdomain service.** The reasons were analysed in 2000 (slow commercial deployment, no clear business requirements, architectural complexity) [S20a], and the field has revisited the design since [S20c]. AMT (RFC 7450) exists to tunnel multicast across unicast-only domains [S20d]. Operators use multicast inside their own networks (not verified here; see #42).
6. **QUIC and HTTP/3 are transport and HTTP mappings, not distribution architectures.** They matter to the survey because LL-HLS/LL-DASH (HTTP) and MoQ (QUIC or WebTransport) ride on them. RFC 9000 (May 2021) and RFC 9114 (Jun 2022) are standards [S12]. A 2021 study compared production QUIC and TCP at Google, Facebook and Cloudflare endpoints [S14]; we read only its abstract, so its comparative results are **PENDING**.
7. **Vendors' latency claims differ by an order of magnitude and are not comparable.** Akamai: 4 to 6 s end-to-end with HLS/DASH/CMAF low latency (product brief, 2025) [S21]. Cloudflare: segmented HLS/DASH "baked 15–30 seconds of latency", LL-HLS around 3 s [S19b]. Brazilian press: 15–40 s behind free-to-air TV (Veja), 15–20 s on YouTube (Canaltech). These measure different things (configuration, measurement point, reference) and should not be placed in one latency column without that caveat.

## 3. Technology profiles

### 3.1 CDNs (Akamai, Cloudflare, multi-CDN)

1. **Model.** Servers distributed across many networks serve HTTP objects (segments, playlists) to viewers from the edge; live adds an origin that packages the stream and edge caches that fetch segments once and serve them many times. Akamai's 2010 architecture paper describes a platform of more than 61,000 servers in nearly 1,000 networks in 70 countries [S1]. Netflix Live uses a purpose-built "Live Origin" in the cloud between the packagers and Open Connect, with segments pushed by PUT and read by CDN GETs [S11].
2. **Replication point.** Edge cache (per-viewer unicast from the edge). The origin and mid-tier see far fewer requests than the viewers send; origin shields and request coalescing handle flash crowds (as summarised in Bentaleb et al. Section IV).
3. **Cost model.** Not studied here (no verified price source). **PENDING:** needs public pricing pages and a stated assumption set; do not estimate without them.
4. **Multi-CDN.** Documented for on-demand video by Adhikari et al. (Netflix, 2012) [S5]; for live, Bentaleb et al. list multi-CDN distribution as a flash-crowd measure.
5. **Cloudflare** is both a CDN and the first announced MoQ relay network [S19b].

### 3.2 ISP-embedded caches (Netflix Open Connect, Google Global Cache)

1. **Model.** The content provider places appliances inside an ISP or at an IXP; they are fed over BGP-announced prefixes and serve the provider's content from within the ISP network.
2. **Netflix Open Connect.** Appliances are free for qualifying ISPs [S7]. Requirements page [S6]: a public ASN, an evaluation of current Netflix traffic "to determine whether embedded OCA(s) can provide sufficient offload", at least 1.2 Gbps of daily inbound capacity per appliance for fill, interconnection with Netflix by peering at a Netflix PoP if possible, connectivity to Netflix's AWS control plane ("If connectivity to AWS is lost, OCAs will stop serving traffic"), 1–2×100G or 2–6×10G ports per appliance and 350–700 W. Netflix says it partners with "over a thousand ISPs" [S7b]. Open Connect for Live: "over 6K locations", "18K+ servers" [S10].
3. **Google Global Cache.** ISPs host GGC nodes; Google says "typically between 70–90% of cacheable traffic can be served from GGC" and that the ISP provides rack space, power and a network connection [S8].
4. **Who is kept out.** No official threshold was found (finding 3). What is verified is the structure: an ASN, peering, 100G/10G capacity, power and rack space, and enough traffic of that provider's own content. A small ISP without that traffic gets no appliance by this route.
5. **Independent measurement.** Gigis et al. (SIGCOMM 2021) measured the expansion of hypergiants' off-nets over seven years [S3]; Böttger et al. (CCR 2018) showed that IXPs are the main substrate of Netflix's CDN [S2]; Calder et al. mapped Google's serving infrastructure [S4]. We read abstracts only; extract the numbers before citing them.

### 3.3 QUIC and HTTP/3 (including LL-HLS and LL-DASH over HTTP/3)

1. **Standards.** QUIC (RFC 9000), TLS in QUIC (RFC 9001), loss detection and congestion control (RFC 9002), HTTP/3 (RFC 9114), unreliable datagrams (RFC 9221) [S12]. Google's 2017 paper describes the deployment of QUIC "on thousands of servers", used by Chrome and YouTube, with an estimated 7% of Internet traffic at the time [S13].
2. **What changes in the network.** Nothing in routers; UDP must pass middleboxes and firewalls. The effect of that on live delivery is not measured here (**PENDING**, #40).
3. **LL-HLS and LL-DASH.** HLS is specified in RFC 8216 (informational, 2017); its second edition is an Internet-Draft (draft-pantos-hls-rfc8216bis-22) [S15]. LL-DASH and CMAF chunked transfer are described in Bentaleb et al. Section V. That LL-HLS or LL-DASH can run over HTTP/3 follows from both being HTTP-based [RFC 9114] but **no measurement of low-latency live over HTTP/3 was collected**. Tang et al. note that HTTP/3 reduces setup latency and TCP head-of-line blocking [Tang et al.]. Treat as a hypothesis for #40.
4. **Production comparison.** Yu and Benson (WWW 2021) compare production QUIC and TCP [S14]. Results **PENDING** (abstract only).

### 3.4 BGP anycast for request routing

1. **Model.** The same prefix is announced from several sites; BGP decides which site a client reaches. Standardised as BCP in RFC 4786 (2006) and discussed architecturally in RFC 7094 (2014) [S18].
2. **Evidence.** Calder et al. (IMC 2015): anycast "usually performs well" but sends roughly 20% of clients to a suboptimal front-end [S18a]. Li et al. (SIGCOMM 2018): load often unbalanced and many queries travel farther than needed [S18b]. Koch et al. (SIGCOMM 2021): in root DNS inflation is common (more than 95% of users), but only 35% of users of Microsoft's anycast CDN see any inflation [S18c]. De Vries et al. (IMC 2017) offer a method to map anycast catchments (Verfploeter) [S18d].
3. **Relevance to live.** Request routing and DDoS resilience; it does not replicate packets. It combines with every other technology in this study. In the survey it appears as a cross-cutting mechanism, not as a delivery architecture.

### 3.5 Media over QUIC (MoQ)

1. **Protocol.** MOQT is a publish/subscribe protocol that "runs over QUIC and WebTransport", works "both point-to-point and through intermediate relays, enabling scalable low-latency delivery", and is media agnostic [S19]. draft-ietf-moq-transport-23, last updated 2 Nov 2026, authors Nandakumar, Vasiliev, Swett and Frindell; intended status Standards Track; datatracker WG milestone: "Dec 2026 Request publication of Publication and Subscription Protocol to IESG" [S19]. The issue text says draft-22 is the interop target; **this was not verified here**.
2. **Relay model.** Publishers announce named tracks; relays forward immutable objects "without parsing or transcoding the media"; subscribers request tracks by name [S19b]. Two subscribers to the same track can run at different latencies at the same time (~100 ms for an interactive subscriber, several seconds for a buffered one) [S19c].
3. **Deployment.** Cloudflare: relay network on every server in datacenters in 330+ cities, announced 22 Aug 2025 [S19b]. Meta: Instagram Live **ingest** on iOS and Android, post of 12 Oct 2026, also presented at DEMOQED 2026 [S19c]. BEAM: press release dated 7 May 2026 about "the first production deployment of Media over QUIC for live streaming, delivering sub-100ms end-to-end latency" (grade B; "first" and "sub-100 ms" are the vendor's own claims) [S19d]. Industry survey: Bitmovin's 10th Video Developer Report (2026, 486 respondents) gives MoQ 2% production use and 28% planning intent (both figures confirmed on the report page on 15 Dec 2026).
4. **Related.** Multicast extension for QUIC (draft-jholland-quic-multicast-09, 2026, Holland, Pardue, Franke, Rose) coordinates multicast delivery "through individual unicast QUIC connections" [S19e]. It is the closest standards-track neighbour of GMTP's idea (network-assisted replication under an end-to-end transport).
5. **Browser reach.** MoQ in browsers runs over WebTransport (Bentaleb et al. Section VI-B; MOQT draft). Per-browser support status was **not verified** here.

### 3.6 IP multicast and AMT (historical reference)

1. **Standards.** Host extensions for IP multicasting (RFC 1112, 1989), source-specific multicast (RFC 4607, 2006), automatic multicast tunnelling (RFC 7450, 2015) [S20].
2. **Why it is not an Internet service.** Diot et al. (IEEE Network, 2000): "The IP multicast service has seen slow commercial deployment by ISPs and carriers"; the open service model, complexity and few applications deterred deployment [S20a]. Almeroth (IEEE Network, 2000) traces the path from the MBone to interdomain multicast [S20b]. Ratnasamy et al. (CCR 2006) propose a different way to implement IP multicast to revisit the pessimism about interdomain routing [S20c].
3. **Role in the survey.** Upper bound and historical reference in the evaluation (#42), and the baseline for the migration-cost argument in #169.

## 4. Comparison matrix

Rows follow the deliverable of #165. "n.c." = not collected (PENDING). References in brackets point to the source list in section 8. The GMTP column is **descriptive**, taken from the project's own documents, and is not a performance claim.

| Property | CDN (HAS / LL-HAS) | ISP-embedded cache | QUIC/HTTP3 | BGP anycast | MoQ | IP multicast / AMT | GMTP (reference) |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Layer | Application (HTTP over TCP or QUIC) | Application (same HTTP delivery), placed inside the ISP | Transport (QUIC over UDP) and HTTP mapping | Network routing, used for request routing | Application pub/sub over QUIC or WebTransport | Network (IP) | Transport (IP protocol 100, or a UDP profile) with relays |
| What must change in the network | Nothing in routers; servers placed at the edge and peering | ISP hosts appliances, ASN, peering, 10G/100G ports, power; AWS control-plane reachability (Netflix) [S6] | Endpoints only; UDP must traverse middleboxes (n.c.) | Several sites announce one prefix [S18] | Relays must be deployed (Cloudflare: 330+ cities) [S19b]; endpoints speak MOQT | Multicast routing in every domain on the path, or AMT tunnels [S20] | Endpoints (kernel or libgmtp) plus relays at the edge; core unchanged by design (see #169) |
| Replication point | Edge cache; per-viewer unicast from the edge | Appliance inside the ISP | Not applicable (per-connection) | Not applicable (selects a site) | Relays in a tree [S19b] | Routers (or AMT relays) | Relays (unicast fan-out by default, optional multicast egress) [relayd doc] |
| Latency (as reported) | Brazil 2026: 15–40 s behind free-to-air TV (press); Akamai claims 4–6 s with LL (vendor) [S21]; Super Bowl LIX: 26 s to 78 s by platform (Phenix, press) | Same as CDN (Netflix: 2-s segments, "industry standard latency", no number) [S10] | Transport has no latency profile of its own; comparison with TCP in production: n.c. [S14] | Adds request-routing inflation (20% of Bing clients suboptimal [S18a]) | Tunable per subscription (~100 ms to seconds) [S19c]; BEAM claims sub-100 ms (vendor) [S19d] | n.c. | n.c. (campaign pending, #143) |
| Scaling | Peaks of 21 M (YouTube) and 59 M (Hotstar) simultaneous viewers reported by the press [S22]; load at the edge grows with viewers | Offloads the ISP's upstream; limited to ISPs that qualify | n.a. | Spreads load across sites; load imbalance observed [S18b] | Relays forward one copy per downstream; no public mega-event measurement found | One copy per link in the delivery tree | n.c. |
| Security | Not assessed here (HTTPS is typical but was not sourced) | TLS; appliance control plane in the cloud [S6] | TLS 1.3 is part of QUIC (RFC 9001) | "Naturally resilient to DDoS attacks" [S18a] | QUIC/WebTransport security | Not assessed here | Open: #168 (origin authentication beyond DTLS) |
| Browser reach | Universal through MSE/EME players (Bentaleb et al.) | Same | Used by Chrome and the YouTube app per the 2017 paper [S13]; other browsers n.c. | Transparent | Via WebTransport; per-browser status n.c. | Not directly usable by browsers (n.c.) | Needs an edge converter (#166) or browser gateway (docs/web-browser-gmtp.md) |
| Maturity | Mature; Akamai 2010: 61,000+ servers [S1] | "Over a thousand ISPs" (Netflix) [S7b] | RFC 9000/9114 [S12] | RFC 4786 (BCP, 2006) [S18] | Internet-Draft, WG milestone Dec 2026 [S19] | RFC 1112 (1989), RFC 7450 [S20] | Prototype; wire spec draft 5 |
| Deployment evidence at scale | Netflix Live: 18K+ servers, 6K+ locations [S10]; Hotstar 59 M (press) | Same | Google (7% of Internet traffic, 2017) [S13] | Bing CDN, root DNS [S18] | Cloudflare network; Meta ingest; BEAM (vendor) [S19] | Intra-operator only (n.c.); not interdomain [S20a] | None public |

## 5. Baselines that can be simulated or emulated (deliverable 2)

| Baseline | Issue | Suggested approach | Why |
| --- | --- | --- | --- |
| HTTP LL-HLS/LL-DASH from origin and CDN edge caches over TCP (Cubic and BBR) | #39 | NS-3.35 with DCE: edge caches at the same nodes as the GMTP relays | Mandatory baseline in the systematic review (synthesis.md in the bot repository); fair placement of caches |
| QUIC/HTTP3 and a MoQ relay tree | #40, #143 | Real kernel on a testbed (netns first; AWS only with Leandro's cost approval). Implementations to use must be chosen and verified in #40 | MoQT is draft-23; no simulator model was verified |
| Netflix Open Connect (appliance inside the ISP) | #165 | Analytical: cache-hit/offload model with the appliance's published fill requirement (1.2 Gbps inbound per appliance) and a stated hit ratio assumption | The control plane and fill policy are proprietary |
| Google Global Cache | #165 | Analytical, same as above | Only the 70–90% cacheable-traffic figure is published [S8] |
| BGP anycast | #165 | Analytical or measurement-based: use published inflation (20%, 35%) as parameters; do not simulate BGP policy | Catchments depend on real topology |
| WebRTC SFU cascade | #41 | Literature only | No verified simulator model |
| Operator multicast-ABR, AMT, BIER | #42 | NS-3 multicast as an upper bound; DVB-mABR and BIER from literature | Documented upper bound |
| Hybrid P2P-CDN | #43 | Literature only (Anjum et al. 2017 survey) | Behaviour depends on peers |

## 6. Survey-ready section draft

The taxonomy section drafted from this study is in `docs/papers/survey/sections/taxonomy.tex` (English, LaTeX, not compiled). It uses the same sources and the same evidence grades.

## 7. Open items for Leandro (decisions and data)

1. **Eligibility thresholds.** Are you willing to ask a Brazilian ISP contact (for example through a regional peering forum) for the current GGC and Open Connect minimum? Until then the survey says only that the official pages publish none and that community figures conflict.
2. **Cost model of CDNs.** Do you want it? It needs public price lists and a scenario; no estimate was made.
3. **MoQ draft revision.** The issue says draft-22 is the interop target; the datatracker shows draft-23 as current. Confirm which revision the experiments (#40) should pin.
4. The Phenix Super Bowl figures were re-read on the Sports Video Group page (Tubi 26 s, Fubo 78 s); the Bitmovin 16% figure for "under 5 s is low latency" was not located again and is not used.

## 8. Source list (grades and verification in `verification-log.md`)

S1 Nygren et al. 2010. S2 Böttger et al. 2018. S3 Gigis et al. 2021. S4 Calder et al. 2013. S5 Adhikari et al. 2012. S6 Netflix Open Connect partner help, requirements for embedded appliances. S7 Netflix Open Connect appliances page; S7b Open Connect home page. S8 Google GGC introduction (Interconnect help). S9 Brasil Peering Forum wiki, "CDN Peering e PNI – Brasil" (last updated 25 Jun 2021); S9b Made4it blog on requesting a Google CDN. S10 Netflix Tech Blog, "Behind the Streams: Three Years Of Live at Netflix. Part 1", 15 Jul 2025. S11 Netflix Tech Blog, "Netflix Live Origin", 15 Dec 2025. S12 RFC 9000, 9001, 9002, 9114, 9221. S13 Langley et al. 2017. S14 Yu and Benson 2021. S15 draft-pantos-hls-rfc8216bis-22 and RFC 8216. S17 DASH-IF, Report on Low Latency DASH. S18 RFC 4786, RFC 7094; S18a Calder et al. 2015; S18b Li et al. 2018; S18c Koch et al. 2021; S18d de Vries et al. 2017. S19 draft-ietf-moq-transport-23; S19b Cloudflare Blog, "MoQ: Refactoring the Internet's real-time media stack", 22 Aug 2025; S19c Meta Engineering, 12 Oct 2026; S19d BEAM press release, 7 May 2026; S19e draft-jholland-quic-multicast-09. S20 RFC 1112, 4607, 7450; S20a Diot et al. 2000; S20b Almeroth 2000; S20c Ratnasamy et al. 2006. S21 Akamai Media Services Live 5 product brief (2025). S22 TechCrunch, 19 Nov 2023, on Hotstar's 59 M concurrent viewers.
