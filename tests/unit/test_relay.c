/* SPDX-License-Identifier: GPL-2.0-only */
#include "gmtp_test.h"
#include "gmtp_hal_mock.h"
#include "gmtp/relay.h"
#include "gmtp/addr.h"

static uint8_t flow_a[16];
static uint8_t flow_b[16];
static uint8_t rid[16];

static void setup(void)
{
	unsigned int i;

	gmtp_mock_reset();
	for (i = 0; i < 16; i++) {
		flow_a[i] = (uint8_t)(0x10 + i);
		flow_b[i] = (uint8_t)(0x80 + i);
		rid[i] = (uint8_t)(0xa0 + i);
	}
}

static void set4(struct gmtp_hal_addr *a, uint8_t a0, uint8_t a1, uint8_t a2,
		 uint8_t a3)
{
	gmtp_addr_set_ipv4_octets(a, a0, a1, a2, a3);
}

static void set6(struct gmtp_hal_addr *a, uint8_t last)
{
	uint8_t ip[16];
	unsigned int i;

	for (i = 0; i < 16; i++)
		ip[i] = 0;
	ip[0] = 0x20;
	ip[1] = 0x01;
	ip[2] = 0x0d;
	ip[3] = 0xb8;
	ip[15] = last;
	gmtp_addr_set_ipv6(a, ip, 0);
}

GMTP_TEST(test_flow_and_clients)
{
	struct gmtp_relay_store s;
	struct gmtp_flow_entry *f;
	struct gmtp_client_entry *c1, *c2, *rep;
	struct gmtp_hal_addr a1, a2;

	setup();
	set4(&a1, 10, 0, 0, 1);
	set4(&a2, 10, 0, 0, 2);
	GMTP_CHECK_EQ_U(gmtp_relay_store_init(&s, 8, 16), GMTP_OK);
	GMTP_CHECK(gmtp_relay_flow_lookup(&s, flow_a) == 0);
	f = gmtp_relay_flow_add(&s, flow_a, rid, 2);
	GMTP_CHECK(f != 0);
	GMTP_CHECK(gmtp_relay_flow_add(&s, flow_a, rid, 2) == f);
	GMTP_CHECK_EQ_U(s.nflows, 1);
	c1 = gmtp_relay_client_add(&s, flow_a, &a1, 5000);
	c2 = gmtp_relay_client_add(&s, flow_a, &a2, 5001);
	GMTP_CHECK(c1 && c2 && c1 != c2);
	GMTP_CHECK_EQ_U(f->nclients, 2);
	rep = gmtp_relay_elect(&s, flow_a);
	GMTP_CHECK(rep != 0);
	GMTP_CHECK(rep->is_reporter);
	GMTP_CHECK_EQ_U(gmtp_relay_client_remove(&s, flow_a, &a1, 5000), GMTP_OK);
	GMTP_CHECK_EQ_U(gmtp_relay_flow_remove(&s, flow_a), GMTP_OK);
	GMTP_CHECK_EQ_U(s.nflows, 0);
	GMTP_CHECK_EQ_U(s.nclients, 0);
	gmtp_relay_store_destroy(&s);
	GMTP_CHECK_EQ_U(gmtp_mock_live_allocs(), 0);
	GMTP_CHECK_EQ_U(gmtp_mock_violations(), 0);
}

GMTP_TEST(test_elect_request)
{
	struct gmtp_relay_store s;
	enum gmtp_elect_code code;
	struct gmtp_hal_addr a1, a2, missing;

	setup();
	set4(&a1, 0, 0, 0, 1);
	set4(&a2, 0, 0, 0, 2);
	set4(&missing, 0, 0, 0, 1);
	gmtp_relay_store_init(&s, 4, 8);
	GMTP_CHECK_EQ_U(gmtp_relay_elect_request(&s, flow_a, &missing, 1, 6),
			GMTP_ELECT_REJECT);
	gmtp_relay_flow_add(&s, flow_a, rid, 1);
	code = gmtp_relay_elect_request(&s, flow_a, &a1, 10, 1);
	GMTP_CHECK_EQ_U(code, GMTP_ELECT_ACCEPT);
	code = gmtp_relay_elect_request(&s, flow_a, &a2, 11, 1);
	/* second client, reporter already at cap 1 -> pending or accept as new reporter */
	GMTP_CHECK(code == GMTP_ELECT_ACCEPT || code == GMTP_ELECT_PENDING);
	gmtp_relay_store_destroy(&s);
	GMTP_CHECK_EQ_U(gmtp_mock_live_allocs(), 0);
}

GMTP_TEST(test_dual_stack_clients)
{
	struct gmtp_relay_store s;
	struct gmtp_flow_entry *f;
	struct gmtp_client_entry *c4, *c6, *cm, *found;
	struct gmtp_hal_addr v4, v6, mapped, other6;

	setup();
	set4(&v4, 192, 0, 2, 1);
	set6(&v6, 1);
	{
		uint8_t ip[16];
		unsigned int i;

		for (i = 0; i < 16; i++)
			ip[i] = 0;
		ip[10] = 0xff;
		ip[11] = 0xff;
		ip[12] = 192;
		ip[13] = 0;
		ip[14] = 2;
		ip[15] = 1;
		gmtp_addr_set_ipv6(&mapped, ip, 0);
	}
	set6(&other6, 2);

	GMTP_CHECK_EQ_U(gmtp_relay_store_init(&s, 4, 8), GMTP_OK);
	f = gmtp_relay_flow_add(&s, flow_a, rid, 6);
	GMTP_CHECK(f != 0);
	c4 = gmtp_relay_client_add(&s, flow_a, &v4, 5000);
	c6 = gmtp_relay_client_add(&s, flow_a, &v6, 5000);
	GMTP_CHECK(c4 && c6 && c4 != c6);
	GMTP_CHECK_EQ_U(f->nclients, 2);
	/* A v4-mapped source is the same client as the IPv4 entry. */
	cm = gmtp_relay_client_add(&s, flow_a, &mapped, 5000);
	GMTP_CHECK(cm == c4);
	GMTP_CHECK_EQ_U(f->nclients, 2);
	found = gmtp_relay_client_lookup(&s, flow_a, &mapped, 5000);
	GMTP_CHECK(found == c4);
	found = gmtp_relay_client_lookup(&s, flow_a, &other6, 5000);
	GMTP_CHECK(found == 0);
	GMTP_CHECK_EQ_U(gmtp_relay_client_remove(&s, flow_a, &v6, 5000), GMTP_OK);
	GMTP_CHECK_EQ_U(f->nclients, 1);
	GMTP_CHECK(gmtp_relay_client_lookup(&s, flow_a, &v4, 5000) == c4);
	gmtp_relay_store_destroy(&s);
	GMTP_CHECK_EQ_U(gmtp_mock_live_allocs(), 0);
}

GMTP_TEST(test_hash_helpers)
{
	uint8_t a[16], b[16];
	unsigned int i;

	for (i = 0; i < 16; i++) { a[i] = (uint8_t)i; b[i] = (uint8_t)i; }
	GMTP_CHECK(gmtp_flowname_eq(a, b));
	GMTP_CHECK_EQ_U(gmtp_hash_flowname(a), gmtp_hash_flowname(b));
	b[0] = 1;
	GMTP_CHECK(!gmtp_flowname_eq(a, b));
	GMTP_CHECK(gmtp_hash_flowname(a) != gmtp_hash_flowname(b));
	gmtp_flowname_copy(b, a);
	GMTP_CHECK(gmtp_flowname_eq(a, b));
	GMTP_CHECK(gmtp_hash_relay_id(a) == gmtp_hash_bytes(a, 16));
}

int main(void)
{
	GMTP_RUN(test_flow_and_clients);
	GMTP_RUN(test_elect_request);
	GMTP_RUN(test_dual_stack_clients);
	GMTP_RUN(test_hash_helpers);
	return GMTP_TEST_SUMMARY();
}
