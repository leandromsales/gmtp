/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
#include "gmtp/relayd.h"
#include "gmtp/proto.h"
#include "gmtp/wire.h"
#include "gmtp_udp.h"

#include <string.h>

static void rewrite_version0(uint8_t *inner, size_t len)
{
	if (len == 0)
		return;
	if ((inner[0] & 0x3u) == 0)
		inner[0] = (uint8_t)((inner[0] & 0xfcu) | GMTP_WIRE_VERSION);
}

int relayd_gateway_native_to_udp(const uint8_t *inner, size_t inner_len,
				 uint8_t origin_family,
				 const uint8_t *origin_addr, uint8_t origin_proto,
				 uint8_t *out, size_t cap, size_t *out_len)
{
	uint8_t copy[2048];
	uint8_t opts[32];
	size_t opts_len = 0, n;
	struct gmtp_wire_pkt pkt;
	struct gmtp_hal_addr origin;

	if (!inner || !out || !out_len || inner_len == 0 || inner_len > sizeof(copy))
		return GMTP_EINVAL;
	if (origin_proto != GMTP_IPPROTO_IANA &&
	    origin_proto != GMTP_IPPROTO_EXPERIMENTAL &&
	    origin_proto != GMTP_IPPROTO_UDP)
		return GMTP_EINVAL;
	if (gmtp_wire_parse(inner, inner_len, &pkt) != GMTP_WIRE_OK)
		return GMTP_EPROTO;
	memcpy(copy, inner, inner_len);
	rewrite_version0(copy, inner_len);
	gmtp_addr_clear(&origin);
	if (origin_family == GMTP_HAL_AF_INET6 && origin_addr)
		gmtp_addr_set_ipv6(&origin, origin_addr, 0);
	else if (origin_addr)
		gmtp_addr_set_ipv4(&origin, origin_addr);
	opts_len = gmtp_udp_opt_append_origin(opts, 0, sizeof(opts), &origin,
					      origin_proto);
	if (opts_len == 0 && origin_addr)
		return GMTP_EINVAL;
	opts_len = gmtp_udp_opt_pad(opts, opts_len, sizeof(opts));
	n = gmtp_udp_build(0, GMTP_UDP_PROFILE_1, opts, opts_len,
			   copy, inner_len, out, cap);
	if (n == 0)
		return GMTP_EMSGSIZE;
	*out_len = n;
	return GMTP_OK;
}

int relayd_gateway_udp_to_native(const uint8_t *udp_payload, size_t len,
				 uint8_t *inner_out, size_t cap, size_t *out_len)
{
	struct gmtp_udp_pkt pkt;
	enum gmtp_udp_rule r;

	if (!udp_payload || !inner_out || !out_len)
		return GMTP_EINVAL;
	r = gmtp_udp_receive(udp_payload, len, 0, &pkt);
	if (r != GMTP_UDP_OK)
		return GMTP_EPROTO;
	if (pkt.shim.k)
		return GMTP_ENOTSUP;
	if (!pkt.has_inner || pkt.shim.inner_len == 0)
		return GMTP_EPROTO;
	if (pkt.shim.inner_len > cap)
		return GMTP_EMSGSIZE;
	memcpy(inner_out, udp_payload + pkt.shim.inner_off, pkt.shim.inner_len);
	*out_len = pkt.shim.inner_len;
	return GMTP_OK;
}
