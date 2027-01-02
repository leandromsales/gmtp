# Positioning of the survey against Bentaleb et al. (2025/2026) and Tang et al. (2026)

**Status:** v1, 15 Dec 2026 (America/Maceio). Answers condition 1 of the feasibility study (#50): *write the positioning table before drafting, and have GMTP-REV attack it.* It has **not** been reviewed yet. All claims about the two surveys come from texts read for this note, as described in section 1.

## 1. The two surveys, verified bibliographic data

| | Bentaleb et al. | Tang et al. |
| --- | --- | --- |
| Title | *Toward One-Second Latency: Evolution of Live Media Streaming* | *Low-Latency Video Streaming: Applications, Challenges, and Trends* |
| Authors | Abdelhak Bentaleb, May Lim, Mehmet N. Akcay, Ali C. Begen, Sarra Hammoudi, Roger Zimmermann | Xun Tang, Qing Li, Junkun Peng, Yuanzheng Tan, Zhenhui Yuan, Yuhong Song, Gabriel-Miro Muntean, Yong Jiang |
| Venue | IEEE Communications Surveys & Tutorials, vol. 28, pp. 2418–2456 (2026 volume) | IEEE Communications Surveys & Tutorials, vol. 28, pp. 6384–6414 (2026 volume) |
| DOI | `10.1109/COMST.2025.3555514` | `10.1109/COMST.2026.3689266` |
| Dates | arXiv v1 5 Oct 2023; arXiv v2 (this version) 28 Mar 2025 (`arXiv:2310.03256`); the DOI carries the 2025 year | IEEE Xplore: date of publication 30 Apr 2026 (document 11501921) |
| Length | 39 journal pages (2418–2456) | 31 journal pages (6384–6414) |
| How checked (15 Dec 2026) | DOI and page range on Crossref; abstract and full text on arXiv (`bentaleb.txt` extraction, 231 KB, keyword counts below) | DOI and page range on Crossref; abstract, publication date, section structure and open-access text on the IEEE Xplore page (the retrievable text was cut at about 100 KB, so counts below are lower bounds for the whole article) |

Note on the Bentaleb year: Crossref lists the volume-28 print year (2026), while the article was online in March 2025 and the arXiv v2 date is 28 Mar 2025. The bibliography file uses the Crossref data (`bentaleb2026one`), as in the feasibility study. Use "2025/2026" in prose only if the venue's reference style asks for the online date.

## 2. What each survey does (read for this note)

**Bentaleb et al.** Organised around the *latency of the whole live pipeline*: Section III workflows and protocols (contribution, ingest, distribution, including push, pull and P2P protocols), Section IV latency sources (preparation, delivery, consumption), V HTTP-based low-latency streaming, VI going beyond HTTP (WebRTC with DASH, and the discussions that led to the IETF MoQ working group), VII media-player enhancements (ABR, playback-speed control, buffer management), VIII the Twitch grand challenge, IX lessons learned. It calls itself a "one-stop reference". Its Table II compares it with eleven earlier surveys on adjacent topics (energy, immersive video, MEC, computation-driven live streaming, cloud video, vehicular networks, 360° video and ABR, HAS ABR, HAS QoE).

**Tang et al.** Organised around *applications and three technical challenges*: Large Data, Network Bandwidth, and Prediction. Sections: applications (transportation, medical, robotics, entertainment), large-scale video data (compression, caching, intelligent delivery), bandwidth constraints and adaptive streaming (protocols, congestion control), QoS/QoE prediction, then AI and generative methods. It has a survey-methodology section (sources, search strategy, inclusion and exclusion, screening). Its abstract motivates the work with XR, remote surgery, cloud gaming, teleoperation and autonomous systems. Its "large-scale" means large *data volume* (compression, caching), not large *audience*.

## 3. Evidence for the gap: keyword counts in the full texts

Counts are case-insensitive matches in the text extracted on 15 Dec 2026. They show where a topic is absent or only passing; they do not prove depth, so the right-hand column says what the passage actually is.

| Topic | Bentaleb (231 KB text) | Tang (retrieved ~100 KB) | What the passage is |
| --- | --- | --- | --- |
| multicast | 5 | 0 | Bentaleb: encoder distribution, end-system multicast in a P2P tree, reference list. No treatment of IP or operator multicast delivery. |
| Media over QUIC / MoQ | 26 | 0 | Bentaleb: Section VI-B, history up to the formation of the IETF working group, and the design intent (relays, WebTransport). Tang: none in the retrieved text. |
| P2P / peer-to-peer | 28 | 0 | Bentaleb: P2P distribution protocols in Section III. |
| flash crowd | 5 | 0 | Bentaleb: one paragraph ("Impact of Flash Crowds"), the Verizon observation of more than 100,000 live sports events, and origin shields. This is **scale discussed as one latency factor**, not as an organising axis. |
| synchroni(s/z)ation | 14 | 2 | Bentaleb: "playback synchronization" listed as one ABR objective (co-watching, betting, multi-angle) and clock synchronisation (NTP, UTCTiming). Tang: clock synchronisation in the experiment examples seen. |
| CDN | 93 | 8 (incl. nomenclature) | Bentaleb: CDN as a latency source (replication, caching, request coalescing, origin shield). |
| Open Connect, anycast, ISP-embedded cache | 0 | 0 | Not covered by either. |
| 5G Broadcast, MBMS, eMBMS | 0 | 0 | Not covered by either. |
| World Cup | 0 | 0 | No mega-event audience data in either. |
| Super Bowl | 1 | 0 | Bentaleb: an anecdote in the introduction (Super Bowl LIII, 2019, more than 45 s from stadium to a device five miles away). |
| WebRTC | 32 | 7 | Bentaleb: Section VI-A, WebRTC with DASH. |
| information-centric (ICN/NDN) | 1 | 0 | Reference list only. |

## 4. Positioning table

Rows are the dimensions a COMST reviewer will test with the question "are there articles already available which cover more or less the same topic at about the same depth?" (feasibility study, section 4). The two columns for Peroni and Dao are abstract-level only (full texts not read for this note) and are kept for context.

| Dimension | Bentaleb et al. (COMST) | Tang et al. (COMST) | Peroni and Gorinsky (CSUR 2025) | Dao et al. (CSUR 2022) | Proposed survey |
| --- | --- | --- | --- | --- | --- |
| Organising question | What contributes to end-to-end latency in live streaming, and how do protocols and players reduce it? | How can Internet video be delivered with low delay for latency-critical applications, given large data, limited bandwidth and the need for prediction? | How does the whole pipeline, from capture to playback, work for long-form video over best-effort networks? | How is live streaming computation (transcoding, caching, resource allocation) optimised? | Why does live latency grow, and diverge between viewers, as audiences reach tens of millions, and which delivery architectures bound it? |
| Audience size as an axis | No. Flash crowds appear as one latency factor in one paragraph. | No. "Large" refers to data volume. | No. Focus is long-form VoD. | No. | **Yes**: concurrency from 10^5 to 10^8 is the organising variable. |
| Viewer-to-viewer latency spread | Mentioned as one ABR objective (playback synchronisation). | Not covered in the retrieved text. | Not covered (abstract). | Not covered (abstract). | **Yes**: metrics, causes, mitigations, cross-platform case. |
| Delivery architectures compared on one axis set | Protocol-centred (HAS, WebRTC, MoQ origin story). | Protocol and transport centred (streaming protocols, congestion control). | Pipeline-centred. | Computation-centred (cloud, edge, P2P). | **Yes**: replication point, state model, addressing, transport, deployability. |
| Network-layer replication (multicast, M-ABR, 5G MBS) | Passing mentions. | None in the retrieved text. | Not covered (abstract). | Not covered (abstract). | **Yes**, as a taxonomy branch with deployment evidence. |
| MoQ and QUIC relays | Up to working-group formation. | None in the retrieved text. | Not covered (abstract). | Pre-MoQ. | **Yes**: IETF drafts (MoQT draft-23, 2 Nov 2026), relay networks, first production uses, graded by evidence. |
| ISP-embedded caches, anycast request routing | No. | No. | CDN in general. | No. | **Yes**, within the CDN branch (study #165). |
| Mega-event measurements | One anecdote. | None. | None. | None. | **Yes**: graded evidence table (peer-reviewed, industry, press). |
| Industry practice vs academic proposals | Case study of the Twitch grand challenge. | Industry efforts for low-latency protocols. | Links to commercial practice. | No. | **Yes**: deployed, trialled, never left simulation. |
| Tutorial component (COMST requirement) | Yes. | Yes. | Yes (survey and tutorial). | No. | Yes; per-stage latency anatomy is **cited from Bentaleb**, not redone. |
| Method transparency | Not a systematic review. | Has a methodology section. | Not systematic (abstract). | Not stated here. | PRISMA-style protocol, double screening, kappa, evidence grades (see `review-protocol-and-human-tasks.md`). |

## 5. Verdict of this table (to be attacked by GMTP-REV)

1. **Survives:** the axis *audience scale × latency spread*. Neither COMST survey takes it as an organising variable. Bentaleb treats scale in one paragraph; Tang does not treat broadcast scale at all.
2. **Does not survive:** a per-stage glass-to-glass decomposition. Bentaleb covers it in depth. The manuscript must cite it for that part and avoid repeating it.
3. **Weak spot to defend:** the claim "no survey of viewer synchronisation at scale" needs the IDMS literature acknowledged (Kanellopoulos 2019; Geerts et al., CHI 2011). The defensible claim is the narrower one: scale, multiple CDNs and platforms.
4. **Moving target:** Bentaleb's MoQ coverage stops at working-group formation, while MoQT is at draft-23 (2 Nov 2026) and Cloudflare, Meta and BEAM have announced deployments (see `delivery-technologies-study.md`). This gap will close in later surveys, so the MoQ part should be written and submitted soon.
5. **Risk:** two COMST latency surveys in about 13 months. A pre-submission enquiry to the COMST Editor-in-Chief with this table (one page) is recommended by the feasibility study. It is an external send and needs Leandro's explicit approval.

## 6. Limits of this note

1. Tang et al. was read from the IEEE Xplore open-access page, truncated at about 100 KB. Absence counts (0) are for the retrieved portion only. Download the full PDF (open access, Creative Commons licence stated on the page) and recount before the table goes to a reviewer.
2. Peroni and Dao: abstract-level. Read both in full before submission.
3. No database search was run for this note; the search for further competing surveys (IEEE Xplore, ACM DL, Scopus) is a human step listed in `review-protocol-and-human-tasks.md`.
