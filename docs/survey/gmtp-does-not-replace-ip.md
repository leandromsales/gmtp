# GMTP does not replace IP: incremental deployment over IP (issue #169)

**Status:** v1, 15 Dec 2026 (America/Maceio). Owner: GMTP-CEO, requested by Leandro on 5 Dec 2026. Written to be reused as a section of Article 1 (Paper B) or of the survey (#50). Sources are in `verification-log.md`; the technology comparison is in `delivery-technologies-study.md`. In the survey the section must keep the neutrality rule (GMTP judged by the same criteria as the others).

## 1. Claim

GMTP is an end-to-end transport that is carried **on top of IP** (as IP protocol 100, or inside UDP), with optional relays at the edge. It does not need a new network layer, a new global addressing scheme, or multicast routing in the core. Its deployment cost is therefore the cost of installing software at endpoints and relays, not the cost of changing the network.

This note defends that claim with what the project's documents and the literature show, and lists the costs that remain.

## 2. The migration-cost argument (outline item 1)

1. **Clean-slate network layers have to be adopted everywhere.** Content-Centric Networking proposes to retrieve content "by name", using "new approaches to routing named content" [Jacobson et al., CoNEXT 2009]. XIA proposes a new architecture with multiple first-class principals, motivated by "limitations in today's host-based IP network architecture" [Anand et al., HotNets 2011]. Both are architectures that routers and hosts would have to run. ICN surveys exist [Ahlgren et al., 2012; Majeed et al., 2017]. This note makes no claim about their merits; the claim is only about *what they require from the network*.
2. **IPv6 shows how slow a network-layer change can be.** IPv6 was specified in RFC 2460 (December 1998), replaced by RFC 8200 (July 2017). Czyz et al. (SIGCOMM 2014) found that adoption varied by two orders of magnitude depending on the metric. Google's statistics page showed 50.15% of its users reaching it over IPv6 on 13 Dec 2026 (page read on 15 Dec 2026). That is roughly 28 years after RFC 2460 for about half of Google's users.
3. **Interdomain IP multicast was proposed in 1989 (RFC 1112) and never became a general Internet service.** Diot et al. (2000) attribute the slow deployment to the carriers' viewpoint: the service model, the complexity and the lack of applications. Almeroth (2000) and Ratnasamy et al. (2006) discuss the history and ways out.

Reading: each of the three examples needs a change in the **core or in every domain**. This is the cost GMTP's design tries to avoid.

## 3. How GMTP avoids that cost (outline item 2), and what is documented

| Statement | Where it is documented | Status |
| --- | --- | --- |
| GMTP uses IP protocol 100, the value IANA lists for GMTP | `docs/iana-protocol-100.md` (IANA registry snapshot of 2 Dec 2026; the reference field is the plain tag [RXB5]) | Documented. **Open:** the registry does not prove the assignment was made for this project (waiting on Leandro, #59) |
| A UDP profile (GMTP-UDP) carries GMTP where native IP protocols do not pass | `docs/spec/gmtp-over-udp.md`, section 1: native IP needs kernel code or raw sockets with administrator rights, and "most NATs and firewalls drop protocols other than TCP, UDP and ICMP" | Documented; wire spec is draft 5 |
| NAT traversal, keepalive and rebinding | `docs/spec/gmtp-over-udp.md` section 7 and `docs/platforms/libgmtp.md` | Specified; behaviour on real NATs not measured here |
| Relays sit between sender and receivers and fan out one trunk copy | `docs/platforms/relayd.md` (role Relay: answers REQUEST, accepts REGISTER, fans DATA out to every joined receiver) | Prototype, tested in CI on a 3-node UDP topology |
| Fan-out is unicast by default, with optional IPv4/IPv6 multicast egress | `docs/platforms/relayd.md` | Documented |
| Relays at edge PoPs and never in the core; multicast only on the last hop | Design intent in issue #169; **not stated as a rule in the repository documents read** | **PENDING:** needs an architecture statement in the repository (ADR) or the thesis text, then cite it |
| Kernel module for Linux and user-space ports (Windows, Apple, Android, FreeBSD, embedded) | `docs/platforms/`, epic #58 | In progress; see #58 |

## 4. Comparison with what exists (outline item 3)

The full matrix is in `delivery-technologies-study.md`. In relation to the migration argument:

1. **CDNs and ISP-embedded caches** (Akamai, Cloudflare, Netflix Open Connect, Google Global Cache) also run over IP and need no new network layer, but they rely on **placing servers in many networks**. Open Connect appliances need a public ASN, peering, 10G/100G ports, 1.2 Gbps of fill capacity per appliance and enough Netflix traffic to justify them [Netflix partner requirements]. No official traffic threshold is published (Netflix, Google); a community wiki lists 5 Gbps for Netflix and "more than 20 Gbps" for Google (2021), while a 2022 blog gives "greater than 3 Gbps" for Google. These numbers are unreconciled, so the claim that small ISPs are excluded is supported only qualitatively.
2. **QUIC/HTTP3** needs only endpoints (and UDP passing through middleboxes). GMTP shares that property when used as GMTP-UDP.
3. **BGP anycast** needs only routing announcements, and it selects sites but does not replicate streams.
4. **MoQ** needs relays but no network change: the closest analogue to GMTP relays. Cloudflare has announced a relay network (330+ cities) and Meta uses MoQ for ingest; GMTP has no comparable deployment.
5. **Multicast extension for QUIC** (draft-jholland-quic-multicast-09) is a standards-track neighbour of the idea of network-assisted replication under an end-to-end transport; it needs multicast-capable networks.

Therefore the honest claim is not that GMTP is cheaper to deploy than MoQ or QUIC, but that **it belongs to the same class as them (endpoint and edge-relay software over IP)** and not to the class of clean-slate architectures or interdomain multicast.

## 5. Residual costs (outline item 4)

1. **Middleboxes.** Native protocol 100 does not cross most NATs and firewalls (spec section 1); that is why the UDP profile exists. Real-network traversal results are **PENDING**.
2. **Operating-system support.** A kernel module on Linux and user-space ports elsewhere; tracked in the epic #58.
3. **Players.** Unmodified browsers and players cannot speak GMTP. An edge converter from GMTP to LL-HLS/CMAF is planned (#166); until it exists, adoption needs custom clients.
4. **Security and ABR.** Origin authentication beyond DTLS and malicious relays are open research (#168); adaptive bitrate is grouped with this item in the issue text (#169, outline item 4).
5. **Protocol number.** The IANA reference for number 100 is unresolved (above).
6. **No production deployment.** There is no public deployment of GMTP; every comparison with deployed systems is architectural unless the campaign (#143, #158) produces data.

## 6. Link to the 2014 thesis (outline item 5)

**PENDING.** The thesis text is not on the bot box. The excerpt that argues for incremental relay deployment must be located in the PhD-thesis project (Leandro's Mac: `phd-thesis/workspace-cursor-phd-thesis`) and cited from the thesis itself. Do not paraphrase it from memory. Action: Leandro or the thesis workspace provides the chapter and page; then this section is completed.

## 7. Brazilian context (outline item 6)

1. **Reported figure.** ASPRO (a trade-association site), citing the Anatel competition-monitoring report for Q3 2026 (published 20 Oct 2026), reports that regional providers hold **55.5%** of fixed broadband accesses, with fibre at 46.92 million connections [ASPRO, 21 Oct 2026, updated 28 Oct 2026]. Another trade site (Transmitter) has headlines reporting 54% for Q2 revised to 56.2%, and "59%"; those pages were seen only as search-result headlines and were **not opened**. The figures appear to differ by definition and release.
2. **Not yet verified against Anatel.** The issue requires re-verification against Anatel data before citing. The Anatel report URL found by search returned HTTP 522 from the box on 15 Dec 2026. **PENDING:** retrieve the Anatel report (or its open-data panel) and cite the exact table.
3. **Why it matters here.** If most Brazilian accesses are served by small and regional ISPs, and those ISPs may not meet embedded-cache thresholds (finding in the study), the architectural gap between mega-event CDN delivery and small-ISP networks is the motivation for edge relays. This is an argument to test, not a result.

## 8. How to use this note

1. In Article 1 or the survey, use sections 2 to 5 after the PENDING items are closed (thesis excerpt, architecture statement for relay placement, Anatel table).
2. Do not claim lower cost than CDNs or MoQ. Claim membership in the endpoint-and-edge class, and give the residual costs.
3. Open decisions for Leandro: whether this section goes to Paper B (#161) or to the survey, and whether the IANA reference point (#59) can be raised with IANA.
