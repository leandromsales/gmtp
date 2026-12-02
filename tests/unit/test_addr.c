/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * IPv4 / IPv6 address helpers, checksums, dual-stack tables (#63).
 */
#include <string.h>
#include "gmtp_test.h"
#include "gmtp_hal_mock.h"
#include "gmtp/addr.h"
#include "gmtp/relay.h"
#include "gmtp/proto.h"
#include "gmtp_udp.h"

static void v6_db8(struct gmtp_hal_addr *a, uint8_t last, uint32_t scope)
{
	uint8_t ip[16];

	memset(ip, 0, sizeof(ip));
	ip[0] = 0x20;
	ip[1] = 0x01;
	ip[2] = 0x0d;
	ip[3] = 0xb8;
	ip[15] = last;
	gmtp_addr_set_ipv6(a, ip, scope);
}

static void v4mapped(struct gmtp_hal_addr *a, uint8_t a0, uint8_t a1, uint8_t a2,
		     uint8_t a3)
{
	uint8_t ip[16];

	memset(ip, 0, sizeof(ip));
	ip[10] = 0xff;
	ip[11] = 0xff;
	ip[12] = a0;
	ip[13] = a1;
	ip[14] = a2;
	ip[15] = a3;
	gmtp_addr_set_ipv6(a, ip, 0);
}

GMTP_TEST(test_addr_v4_v6_and_mapped)
{
	struct gmtp_hal_addr a, b, c;
	uint8_t field[4];

	gmtp_addr_set_ipv4_octets(&a, 192, 0, 2, 1);
	GMTP_CHECK_EQ_U(a.family, GMTP_HAL_AF_INET4);
	GMTP_CHECK(gmtp_addr_eq(&a, &a));
	GMTP_CHECK(!gmtp_addr_is_unspecified(&a));
	GMTP_CHECK(!gmtp_addr_is_multicast(&a));
	GMTP_CHECK(!gmtp_addr_is_loopback(&a));

	gmtp_addr_set_ipv4_octets(&b, 127, 0, 0, 1);
	GMTP_CHECK(gmtp_addr_is_loopback(&b));
	GMTP_CHECK(!gmtp_addr_eq(&a, &b));

	v6_db8(&c, 1, 0);
	GMTP_CHECK_EQ_U(c.family, GMTP_HAL_AF_INET6);
	GMTP_CHECK(!gmtp_addr_eq(&a, &c));
	GMTP_CHECK_EQ_U(gmtp_addr_to_ipv4_field(&c, field), GMTP_EINVAL);
	GMTP_CHECK_EQ_U(gmtp_addr_to_ipv4_field(&a, field), GMTP_OK);
	GMTP_CHECK_EQ_U(field[0], 192);
	GMTP_CHECK_EQ_U(field[3], 1);

	v4mapped(&b, 192, 0, 2, 1);
	GMTP_CHECK(gmtp_addr_is_v4mapped(&b));
	GMTP_CHECK(gmtp_addr_eq(&a, &b));
	GMTP_CHECK_EQ_U(gmtp_addr_hash(&a), gmtp_addr_hash(&b));
	GMTP_CHECK_EQ_U(gmtp_addr_to_ipv4_field(&b, field), GMTP_OK);
	GMTP_CHECK_EQ_U(field[0], 192);
	GMTP_CHECK_EQ_U(field[3], 1);

	gmtp_addr_unmap_v4mapped(&b);
	GMTP_CHECK_EQ_U(b.family, GMTP_HAL_AF_INET4);
	GMTP_CHECK(gmtp_addr_eq(&a, &b));

	v6_db8(&a, 1, 0);
	v6_db8(&b, 1, 2);
	GMTP_CHECK(!gmtp_addr_eq(&a, &b)); /* scope_id differs */
	v6_db8(&c, 2, 0);
	GMTP_CHECK(!gmtp_addr_eq(&a, &c));
	GMTP_CHECK(gmtp_addr_hash(&a) != gmtp_addr_hash(&c));

	gmtp_addr_clear(&a);
	GMTP_CHECK(gmtp_addr_is_unspecified(&a));
	gmtp_addr_set_ipv4_octets(&a, 0, 0, 0, 0);
	GMTP_CHECK(gmtp_addr_is_unspecified(&a));
}

GMTP_TEST(test_addr_multicast_groups)
{
	struct gmtp_hal_addr a, b;
	uint8_t key[16], key2[16];
	unsigned int i;

	for (i = 0; i < 16; i++) {
		key[i] = (uint8_t)(0x11 + i);
		key2[i] = (uint8_t)(0x21 + i);
	}
	gmtp_addr_make_org_mcast(&a, GMTP_HAL_AF_INET4, key, sizeof(key));
	GMTP_CHECK(gmtp_addr_is_multicast(&a));
	GMTP_CHECK(gmtp_addr_is_org_local_mcast(&a));
	GMTP_CHECK_EQ_U(a.bytes[0], 239);
	GMTP_CHECK_EQ_U((unsigned)(a.bytes[1] & 0xfcu), 192);

	gmtp_addr_make_org_mcast(&b, GMTP_HAL_AF_INET4, key2, sizeof(key2));
	GMTP_CHECK(gmtp_addr_is_org_local_mcast(&b));
	GMTP_CHECK(!gmtp_addr_eq(&a, &b));

	gmtp_addr_make_org_mcast(&a, GMTP_HAL_AF_INET6, key, sizeof(key));
	GMTP_CHECK(gmtp_addr_is_multicast(&a));
	GMTP_CHECK(gmtp_addr_is_org_local_mcast(&a));
	GMTP_CHECK_EQ_U(a.bytes[0], 0xff);
	GMTP_CHECK_EQ_U(a.bytes[1], 0x18);
	GMTP_CHECK_EQ_U(gmtp_addr_ipv6_scope(&a), 8);

	gmtp_addr_make_org_mcast(&b, GMTP_HAL_AF_INET6, key2, sizeof(key2));
	GMTP_CHECK_EQ_U(gmtp_addr_ipv6_scope(&b), 8);
	GMTP_CHECK(!gmtp_addr_eq(&a, &b));

	/* ff38::/16 is also an organization-local (P=1) group. */
	{
		uint8_t ip[16];

		memset(ip, 0, sizeof(ip));
		ip[0] = 0xff;
		ip[1] = 0x38;
		ip[15] = 1;
		gmtp_addr_set_ipv6(&a, ip, 0);
		GMTP_CHECK(gmtp_addr_is_org_local_mcast(&a));
		GMTP_CHECK_EQ_U(gmtp_addr_ipv6_scope(&a), 8);
	}
}

GMTP_TEST(test_addr_udp_checksum)
{
	struct gmtp_hal_addr s, d, sm, dm;
	uint8_t udp[8] = { 0xef, 0x2e, 0xef, 0x2e, 0x00, 0x08, 0x00, 0x00 };
	uint8_t udp2[10] = { 0xef, 0x2e, 0xef, 0x2e, 0x00, 0x0a, 0x00, 0x00,
			     0x61, 0x62 };
	uint16_t c;

	gmtp_addr_set_ipv4_octets(&s, 192, 0, 2, 1);
	gmtp_addr_set_ipv4_octets(&d, 192, 0, 2, 2);
	c = gmtp_addr_udp_checksum(&s, &d, udp, sizeof(udp));
	GMTP_CHECK_EQ_U(c, 0x9d7c);
	udp[6] = (uint8_t)(c >> 8);
	udp[7] = (uint8_t)c;
	GMTP_CHECK(gmtp_addr_udp_checksum_ok(&s, &d, udp, sizeof(udp)));
	udp[7] ^= 1;
	GMTP_CHECK(!gmtp_addr_udp_checksum_ok(&s, &d, udp, sizeof(udp)));

	c = gmtp_addr_udp_checksum(&s, &d, udp2, sizeof(udp2));
	GMTP_CHECK_EQ_U(c, 0x3c16);
	udp2[6] = (uint8_t)(c >> 8);
	udp2[7] = (uint8_t)c;
	GMTP_CHECK(gmtp_addr_udp_checksum_ok(&s, &d, udp2, sizeof(udp2)));

	v4mapped(&sm, 192, 0, 2, 1);
	v4mapped(&dm, 192, 0, 2, 2);
	GMTP_CHECK_EQ_U(gmtp_addr_udp_checksum(&sm, &dm, udp2, sizeof(udp2)),
			0x3c16);

	v6_db8(&s, 1, 0);
	v6_db8(&d, 2, 0);
	udp[6] = 0;
	udp[7] = 0;
	c = gmtp_addr_udp_checksum(&s, &d, udp, sizeof(udp));
	GMTP_CHECK_EQ_U(c, 0xc60b);
	udp[6] = (uint8_t)(c >> 8);
	udp[7] = (uint8_t)c;
	GMTP_CHECK(gmtp_addr_udp_checksum_ok(&s, &d, udp, sizeof(udp)));

	udp2[6] = 0;
	udp2[7] = 0;
	c = gmtp_addr_udp_checksum(&s, &d, udp2, sizeof(udp2));
	GMTP_CHECK_EQ_U(c, 0x64a5);

	/* Mixed families are invalid. */
	gmtp_addr_set_ipv4_octets(&d, 192, 0, 2, 2);
	GMTP_CHECK_EQ_U(gmtp_addr_udp_checksum(&s, &d, udp, sizeof(udp)), 0);
}

GMTP_TEST(test_wire_ipv6_nexthdr)
{
	uint8_t ip6[40], ip4[20];

	memset(ip6, 0, sizeof(ip6));
	ip6[0] = 0x60;
	GMTP_CHECK_EQ_U(gmtp_wire_ipv6_set_nexthdr(ip6, sizeof(ip6), GMTP_IPPROTO_UDP), 0);
	GMTP_CHECK_EQ_U(ip6[6], GMTP_IPPROTO_UDP);
	GMTP_CHECK(gmtp_wire_ipv6_set_nexthdr(ip6, 39, GMTP_IPPROTO_UDP) < 0);
	memset(ip4, 0, sizeof(ip4));
	ip4[0] = 0x45;
	GMTP_CHECK(gmtp_wire_ipv6_set_nexthdr(ip4, sizeof(ip4), GMTP_IPPROTO_UDP) < 0);
}

GMTP_TEST(test_udp_options_and_collect)
{
	struct gmtp_wire_pkt p;
	struct gmtp_udp_pkt u;
	struct gmtp_udp_addrs addrs;
	struct gmtp_hal_addr tgt, org, mcst, r0, r1;
	uint8_t inner[128], opts[64], dgram[256];
	size_t ni, no, nd;
	enum gmtp_udp_rule r;

	memset(&p, 0, sizeof(p));
	p.hdr.version = 1;
	p.hdr.type = GMTP_WIRE_REQUEST;
	p.hdr.hdrlen = GMTP_WIRE_FIXED_LEN;
	p.hdr.sport = 49200;
	p.hdr.dport = 2000;
	p.hdr.seq = 7;
	ni = gmtp_wire_build(&p, inner, sizeof(inner));
	GMTP_CHECK(ni == GMTP_WIRE_FIXED_LEN);

	v6_db8(&tgt, 0x10, 0);
	v6_db8(&org, 0x02, 0);
	no = 0;
	no = gmtp_udp_opt_append_target(opts, no, sizeof(opts), &tgt, 61230);
	GMTP_CHECK(no == 22);
	no = gmtp_udp_opt_append_origin(opts, no, sizeof(opts), &org, GMTP_IPPROTO_UDP);
	GMTP_CHECK(no == 22 + 20);
	no = gmtp_udp_opt_pad(opts, no, sizeof(opts));
	GMTP_CHECK((no & 3) == 0);
	nd = gmtp_udp_build(0, GMTP_UDP_PROFILE_1, opts, no, inner, ni, dgram, sizeof(dgram));
	GMTP_CHECK(nd > 0);
	r = gmtp_udp_receive(dgram, nd, 0, &u);
	GMTP_CHECK_EQ_U(r, GMTP_UDP_OK);
	GMTP_CHECK_EQ_U(gmtp_udp_collect_addrs(&u, 0, 0, &addrs), GMTP_OK);
	GMTP_CHECK(addrs.has_target);
	GMTP_CHECK(gmtp_addr_eq(&addrs.target, &tgt));
	GMTP_CHECK_EQ_U(addrs.target_udp_port, 61230);
	GMTP_CHECK(addrs.has_origin);
	GMTP_CHECK(gmtp_addr_eq(&addrs.origin, &org));
	GMTP_CHECK_EQ_U(addrs.origin_proto, GMTP_IPPROTO_UDP);

	/* REQUESTNOTIFY with an IPv6 organization-local channel (ADDR6 field 2). */
	memset(&p, 0, sizeof(p));
	p.hdr.version = 1;
	p.hdr.type = GMTP_WIRE_REQUESTNOTIFY;
	p.hdr.hdrlen = (uint16_t)gmtp_wire_min_hdrlen(GMTP_WIRE_REQUESTNOTIFY);
	p.v.reqnotify.rn_code = 0;
	ni = gmtp_wire_build(&p, inner, sizeof(inner));
	GMTP_CHECK(ni == p.hdr.hdrlen);
	gmtp_addr_make_org_mcast(&mcst, GMTP_HAL_AF_INET6, p.hdr.flowname, 16);
	no = gmtp_udp_opt_append_addr6(opts, 0, sizeof(opts),
				       GMTP_UDP_ADDR6_FID_MCST, 0, mcst.bytes);
	no = gmtp_udp_opt_pad(opts, no, sizeof(opts));
	nd = gmtp_udp_build(0, 1, opts, no, inner, ni, dgram, sizeof(dgram));
	r = gmtp_udp_receive(dgram, nd, 0, &u);
	GMTP_CHECK_EQ_U(r, GMTP_UDP_OK);
	GMTP_CHECK_EQ_U(gmtp_udp_collect_addrs(&u, 0, 0, &addrs), GMTP_OK);
	GMTP_CHECK(addrs.has_mcst);
	GMTP_CHECK(gmtp_addr_eq(&addrs.mcst, &mcst));
	GMTP_CHECK(gmtp_addr_is_org_local_mcast(&addrs.mcst));

	/* REGISTER_REPLY: first relay IPv4, second IPv6 (ADDR6 field 4 index 1). */
	memset(&p, 0, sizeof(p));
	p.hdr.version = 1;
	p.hdr.type = GMTP_WIRE_REGISTER_REPLY;
	p.v.route.nrelays = 2;
	p.v.route.ucc_type = 0;
	p.hdr.hdrlen = (uint16_t)gmtp_wire_needed_hdrlen(&p);
	gmtp_addr_set_ipv4_octets(&r0, 192, 0, 2, 10);
	gmtp_addr_to_ipv4_field(&r0, p.relays[0].ip);
	v6_db8(&r1, 0x51, 0);
	/* IPv4 field of the IPv6 entry stays 0.0.0.0 */
	ni = gmtp_wire_build(&p, inner, sizeof(inner));
	no = gmtp_udp_opt_append_addr6(opts, 0, sizeof(opts),
				       GMTP_UDP_ADDR6_FID_RELAY, 1, r1.bytes);
	no = gmtp_udp_opt_pad(opts, no, sizeof(opts));
	nd = gmtp_udp_build(0, 1, opts, no, inner, ni, dgram, sizeof(dgram));
	r = gmtp_udp_receive(dgram, nd, 0, &u);
	GMTP_CHECK_EQ_U(r, GMTP_UDP_OK);
	GMTP_CHECK_EQ_U(gmtp_udp_collect_addrs(&u, 0, 0, &addrs), GMTP_OK);
	GMTP_CHECK_EQ_U(addrs.nrelays, 2);
	GMTP_CHECK(gmtp_addr_eq(&addrs.relays[0], &r0));
	GMTP_CHECK(gmtp_addr_eq(&addrs.relays[1], &r1));

	/* Dual-stack flow keys: v4-mapped equals IPv4, IPv6 is distinct. */
	{
		struct gmtp_udp_flow_key k4, km, k6, k6b;
		struct gmtp_hal_addr loc, rem, remm, rem6;

		gmtp_addr_set_ipv4_octets(&loc, 192, 0, 2, 1);
		gmtp_addr_set_ipv4_octets(&rem, 192, 0, 2, 2);
		v4mapped(&remm, 192, 0, 2, 2);
		v6_db8(&rem6, 2, 0);
		gmtp_udp_flow_key_init(&k4, &rem, 5000, 2000, &loc, 61230, 49200);
		gmtp_udp_flow_key_init(&km, &remm, 5000, 2000, &loc, 61230, 49200);
		gmtp_udp_flow_key_init(&k6, &rem6, 5000, 2000, &loc, 61230, 49200);
		GMTP_CHECK(gmtp_udp_flow_key_eq(&k4, &km));
		GMTP_CHECK_EQ_U(gmtp_udp_flow_key_hash(&k4), gmtp_udp_flow_key_hash(&km));
		GMTP_CHECK(!gmtp_udp_flow_key_eq(&k4, &k6));
		gmtp_udp_flow_key_init(&k6b, &rem6, 5001, 2000, &loc, 61230, 49200);
		GMTP_CHECK(!gmtp_udp_flow_key_eq(&k6, &k6b));
	}

	/* Multicast match key. */
	{
		struct gmtp_udp_mcast_key m1, m2;
		uint8_t flow[16];

		memset(flow, 0xa5, sizeof(flow));
		gmtp_udp_mcast_key_init(&m1, flow, &mcst, 61230);
		gmtp_udp_mcast_key_init(&m2, flow, &mcst, 61230);
		GMTP_CHECK(gmtp_udp_mcast_key_eq(&m1, &m2));
		GMTP_CHECK_EQ_U(gmtp_udp_mcast_key_hash(&m1), gmtp_udp_mcast_key_hash(&m2));
		gmtp_udp_mcast_key_init(&m2, flow, &mcst, 61231);
		GMTP_CHECK(!gmtp_udp_mcast_key_eq(&m1, &m2));
	}

}

GMTP_TEST(test_udp_channel_table_dual_stack)
{
	struct gmtp_udp_channel_table t;
	struct gmtp_udp_handle storage[8];
	struct gmtp_hal_addr v4, v6, mapped, other;
	const struct gmtp_udp_handle *h;
	struct gmtp_udp_handle *a, *b;

	gmtp_mock_reset();
	GMTP_CHECK_EQ_U(gmtp_udp_channel_table_init(&t, storage, 8), GMTP_OK);
	gmtp_addr_set_ipv4_octets(&v4, 10, 0, 0, 1);
	v6_db8(&v6, 9, 0);
	v4mapped(&mapped, 10, 0, 0, 1);
	gmtp_addr_set_ipv4_octets(&other, 10, 0, 0, 2);

	a = gmtp_udp_channel_add(&t, 0xcb91, 49200, 5000, &v4, 1);
	b = gmtp_udp_channel_add(&t, 0xc094, 2000, 61230, &v6, 0);
	GMTP_CHECK(a && b && a != b);
	GMTP_CHECK_EQ_U(t.n, 2);

	/* v4-mapped source matches the IPv4 handle (section 10.1). */
	h = gmtp_udp_channel_lookup(&t, 0xcb91, &mapped, 5000, 49200);
	GMTP_CHECK(h == a);
	h = gmtp_udp_channel_lookup(&t, 0xcb91, &other, 5000, 49200);
	GMTP_CHECK(h == 0);
	h = gmtp_udp_channel_lookup(&t, 0xc094, &v6, 61230, 2000);
	GMTP_CHECK(h == b);

	GMTP_CHECK_EQ_U(gmtp_udp_channel_remove(&t, 0xcb91, &v4, 5000, 49200), GMTP_OK);
	GMTP_CHECK_EQ_U(t.n, 1);
	GMTP_CHECK(gmtp_udp_channel_lookup(&t, 0xcb91, &v4, 5000, 49200) == 0);
	gmtp_udp_channel_table_destroy(&t);
	GMTP_CHECK_EQ_U(gmtp_mock_live_allocs(), 0);
	GMTP_CHECK_EQ_U(gmtp_mock_violations(), 0);
}

int main(void)
{
	GMTP_RUN(test_addr_v4_v6_and_mapped);
	GMTP_RUN(test_addr_multicast_groups);
	GMTP_RUN(test_addr_udp_checksum);
	GMTP_RUN(test_wire_ipv6_nexthdr);
	GMTP_RUN(test_udp_options_and_collect);
	GMTP_RUN(test_udp_channel_table_dual_stack);
	return GMTP_TEST_SUMMARY();
}
