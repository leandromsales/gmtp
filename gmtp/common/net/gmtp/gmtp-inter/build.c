/*
 * build.c
 *
 *  Created on: 27/05/2015
 *      Author: wendell
 */

#include <linux/phy.h>
#include <linux/etherdevice.h>
#include <net/ip.h>
#include <net/sch_generic.h>
#include <linux/kernel.h>

#include <uapi/linux/gmtp.h>
#include <linux/gmtp.h>
#include "../gmtp.h"

#include "gmtp-inter.h"

/*
 * Make room for @len more bytes at the tail of a received skb before
 * skb_put(). Received skbs often have no tailroom (skb_over_panic seen in
 * ns-3-dce when a REQUEST was turned into a REQUESTNOTIFY in place).
 * May reallocate the head: callers must reload gmtp_hdr()/ip_hdr().
 */
static int gmtp_inter_skb_grow_tail(struct sk_buff *skb, unsigned int len)
{
	int tailroom;

	if (skb_linearize(skb))
		return -ENOMEM;
	tailroom = skb_tailroom(skb);
	if (tailroom >= (int)len && !skb_cloned(skb))
		return 0;
	return pskb_expand_head(skb, 0,
			tailroom >= (int)len ? 0 : (int)len - tailroom,
			GFP_ATOMIC);
}

struct gmtp_hdr *gmtp_inter_make_route_hdr(struct sk_buff *skb)
{
	struct gmtp_hdr *gh = gmtp_hdr(skb);
	__u8 *transport_header;

	struct gmtp_hdr *gh_cpy;
	struct gmtp_hdr_register_reply *gh_reply = gmtp_hdr_register_reply(skb);

	unsigned int nrelays = gh_reply->nrelays;
	int gmtp_hdr_len;

	gmtp_pr_func();

	if (nrelays > GMTP_MAX_RELAY_NUM)
		return NULL;
	gmtp_hdr_len = sizeof(struct gmtp_hdr) +
			sizeof(struct gmtp_hdr_route) +
			(nrelays * sizeof(struct gmtp_hdr_relay));

	transport_header = kmalloc(gmtp_hdr_len, gfp_any());
	if (!transport_header)
		return NULL;
	memset(transport_header, 0, gmtp_hdr_len);

	gh_cpy = (struct gmtp_hdr *) transport_header;
	memcpy(gh_cpy, gh, gmtp_hdr_len /*sizeof(struct gmtp_hdr)*/);

	gh_cpy->version = GMTP_VERSION;
	gh_cpy->type = GMTP_PKT_ROUTE_NOTIFY;
	gh_cpy->hdrlen = gmtp_hdr_len;
	pr_info("Original gh->transm_r: %u B/s\n", gh->transm_r);
	/*gh_cpy->transm_r = entry->transm_r;*/
	gh_cpy->relay = 1;
	gh_cpy->dport = gh->sport;
	gh_cpy->sport = gh->dport;

	return gh_cpy;
}

struct gmtp_hdr *gmtp_inter_make_request_notify_hdr(struct sk_buff *skb,
		struct gmtp_inter_entry *entry, __be16 new_sport,
		__be16 new_dport, struct gmtp_client *my_reporter,
		__u8 max_nclients, __u8 code)
{
	struct gmtp_hdr *gh = gmtp_hdr(skb);
	__u8 *transport_header;

	struct gmtp_hdr *gh_cpy;
	struct gmtp_hdr_reqnotify *gh_rnotify;

	int gmtp_hdr_len = sizeof(struct gmtp_hdr)
			+ sizeof(struct gmtp_hdr_reqnotify);

	gmtp_pr_func();

	transport_header = kzalloc(gmtp_hdr_len, gfp_any());
	if(transport_header == NULL)
		return NULL;

	gh_cpy = (struct gmtp_hdr *)transport_header;
	memcpy(gh_cpy, gh, sizeof(struct gmtp_hdr));

	gh_cpy->version = GMTP_VERSION;
	gh_cpy->type = GMTP_PKT_REQUESTNOTIFY;
	gh_cpy->hdrlen = gmtp_hdr_len;
	gh_cpy->relay = 1;
	gh_cpy->sport = new_sport;
	gh_cpy->dport = new_dport;

	gh_rnotify = (struct gmtp_hdr_reqnotify*)(transport_header
			+ sizeof(struct gmtp_hdr));

	gh_rnotify->rn_code = code;
	gh_rnotify->mcst_addr = entry->channel_addr;
	gh_rnotify->mcst_port = entry->channel_port;
	memcpy(gh_rnotify->relay_id, gmtp_info->relay_id, GMTP_RELAY_ID_LEN);

	if(my_reporter != NULL) {
		gh_rnotify->reporter_addr = my_reporter->addr;
		gh_rnotify->reporter_port = my_reporter->port;
		gh_rnotify->max_nclients = max_nclients;
		my_reporter->nclients++;
	}

	pr_info("ReqNotify => Ch: %pI4@%-5d | Code: %u | max_nclients: %u\n",
					&gh_rnotify->mcst_addr,
					ntohs(gh_rnotify->mcst_port),
					gh_rnotify->rn_code,
					gh_rnotify->max_nclients);

	pr_info("Reporter: %pI4@%-5d\n", &gh_rnotify->reporter_addr,
			ntohs(gh_rnotify->reporter_port));

	return gh_cpy;
}


int gmtp_inter_make_request_notify(struct sk_buff *skb, __be32 new_saddr,
		__be16 new_sport, __be32 new_daddr, __be16 new_dport,
		struct gmtp_client *reporter, __u8 max_nclients, __u8 code)
{
	int ret = NF_ACCEPT;

	struct gmtp_hdr *gh = gmtp_hdr(skb);
	struct iphdr *iph = ip_hdr(skb);
	struct gmtp_inter_entry *entry;
	unsigned int skb_len = skb->len;
	struct gmtp_hdr *new_gh;
	int gmtp_hdr_len = sizeof(struct gmtp_hdr)
			+ sizeof(struct gmtp_hdr_reqnotify);

	gmtp_pr_func();

	entry = gmtp_inter_lookup_media(gmtp_inter.hashtable, gh->flowname);
	if(entry == NULL) {
		gmtp_print_warning("Failed to lookup media info in table...");
		goto fail;
	}

	/* Delete REQUEST or REGISTER-REPLY specific header */
	skb_trim(skb, (skb_len - gmtp_packet_hdr_variable_len(gh->type)));

	new_gh = gmtp_inter_make_request_notify_hdr(skb, entry, new_sport,
			new_dport, reporter, max_nclients, code);
	if(new_gh == NULL)
		goto fail;

	if(gmtp_inter_skb_grow_tail(skb, sizeof(struct gmtp_hdr_reqnotify))) {
		kfree(new_gh);
		goto fail;
	}
	gh = gmtp_hdr(skb);
	iph = ip_hdr(skb);

	skb_put(skb, sizeof(struct gmtp_hdr_reqnotify));
	memcpy(gh, new_gh, gmtp_hdr_len);
	kfree(new_gh);

	iph->saddr = new_saddr;
	iph->daddr = new_daddr;
	iph->tot_len = htons(skb->len);
	ip_send_check(iph);

	return ret;

fail:
	ret = NF_DROP;
	return ret;
}

struct gmtp_hdr *gmtp_inter_make_register_reply_hdr(struct sk_buff *skb,
		struct gmtp_inter_entry *entry, __be16 new_sport,
		__be16 new_dport)
{
	struct gmtp_hdr *gh = gmtp_hdr(skb);
	struct gmtp_hdr *gh_cpy;
	struct gmtp_hdr_register_reply *gh_reply;
	__u8 *transport_header;

	int relay_len = sizeof(struct gmtp_hdr_relay);
	int gmtp_hdr_len = sizeof(struct gmtp_hdr)
			+ sizeof(struct gmtp_hdr_register_reply)
			+ relay_len;
	struct gmtp_hdr_relay *relay;

	gmtp_pr_func();

	transport_header = kzalloc(gmtp_hdr_len, gfp_any());
	if(transport_header == NULL)
		return NULL;

	gh_cpy = (struct gmtp_hdr *)transport_header;
	memcpy(gh_cpy, gh, sizeof(struct gmtp_hdr));

	gh_cpy->version = GMTP_VERSION;
	gh_cpy->type = GMTP_PKT_REGISTER_REPLY;
	gh_cpy->hdrlen = gmtp_hdr_len;
	gh_cpy->transm_r = entry->transm_r;
	gh_cpy->server_rtt = entry->server_rtt;
	gh_cpy->relay = 1;
	gh_cpy->sport = new_sport;
	gh_cpy->dport = new_dport;

	gh_reply = (struct gmtp_hdr_register_reply*)(transport_header
				+ sizeof(struct gmtp_hdr));
	gh_reply->ucc_type = entry->ucc_type;
	/* CCID-capable builder must append its own relay-list entry
	 * (#138 / Section 8.5) so the expected selector id is this relay. */
	gh_reply->nrelays = 1;
	relay = (struct gmtp_hdr_relay *)(transport_header
			+ sizeof(struct gmtp_hdr)
			+ sizeof(struct gmtp_hdr_register_reply));
	if (gmtp_info)
		memcpy(relay->relay_id, gmtp_info->relay_id,
		       sizeof(gmtp_info->relay_id));
	if (skb->dev)
		relay->relay_ip = gmtp_dev_ip(skb->dev);

	return gh_cpy;
}
EXPORT_SYMBOL_GPL(gmtp_inter_make_register_reply_hdr);

int gmtp_inter_make_delegate_reply(struct sk_buff *skb, struct gmtp_relay *relay,
		struct gmtp_inter_entry *entry)
{
	struct gmtp_hdr *gh = gmtp_hdr(skb);
	struct iphdr *iph = ip_hdr(skb);
	struct ethhdr *eth = eth_hdr(skb);
	struct gmtp_hdr_delegate *ghd;
	unsigned int skb_len = skb->len;
	int gmtp_hdr_len = sizeof(struct gmtp_hdr)
			+ sizeof(struct gmtp_hdr_delegate);

	gmtp_pr_func();

	/* Delete ACK specific header */
	skb_trim(skb, (skb_len - gmtp_packet_hdr_variable_len(gh->type)));

	if(gmtp_inter_skb_grow_tail(skb, sizeof(struct gmtp_hdr_delegate)))
		return NF_DROP;
	gh = gmtp_hdr(skb);
	iph = ip_hdr(skb);
	eth = eth_hdr(skb);

	gh->type = GMTP_PKT_DELEGATE_REPLY;
	gh->hdrlen = gmtp_hdr_len;
	gh->sport = entry->my_port;

	ghd = (struct gmtp_hdr_delegate*)skb_put(skb,
			sizeof(struct gmtp_hdr_delegate));
	memcpy(ghd->relay.relay_id, relay->relay_id, GMTP_RELAY_ID_LEN);
	ghd->relay.relay_ip = relay->addr;
	ghd->relay_port = relay->port;

	iph->saddr = entry->my_addr;
	iph->tot_len = htons(skb->len);
	ip_send_check(iph);

	ether_addr_copy(eth->h_source, entry->dev_in->dev_addr);

	return NF_ACCEPT;
}

struct gmtp_hdr *gmtp_inter_make_reset_hdr(struct sk_buff *skb, __u8 code)
{
	struct gmtp_hdr *gh = gmtp_hdr(skb);
	__u8 *transport_header;

	struct gmtp_hdr *gh_cpy;
	struct gmtp_hdr_reset *gh_reset;

	int gmtp_hdr_len = sizeof(struct gmtp_hdr)
			+ sizeof(struct gmtp_hdr_reset);

	gmtp_pr_func();

	transport_header = kzalloc(gmtp_hdr_len, gfp_any());
	if(transport_header == NULL)
		return NULL;

	gh_cpy = (struct gmtp_hdr *)transport_header;
	memcpy(gh_cpy, gh, sizeof(struct gmtp_hdr));

	gh_cpy->type = GMTP_PKT_RESET;
	gh_cpy->hdrlen = gmtp_hdr_len;
	gh_cpy->relay = 1;
	swap(gh_cpy->sport, gh_cpy->dport);

	gh_reset = (struct gmtp_hdr_reset*)(transport_header
			+ sizeof(struct gmtp_hdr));

	gh_reset->reset_code = code;

	switch (gh_reset->reset_code) {
	case GMTP_RESET_CODE_PACKET_ERROR:
		gh_reset->reset_data[0] = gh->type;
		break;
	default:
		break;
	}

	return gh_cpy;
}


int gmtp_inter_make_reset(struct sk_buff *skb, struct gmtp_hdr *gh_reset)
{
	struct gmtp_hdr *gh = gmtp_hdr(skb);
	struct iphdr *iph = ip_hdr(skb);
	int gmtp_hdr_len = sizeof(struct gmtp_hdr)
			+ sizeof(struct gmtp_hdr_reset);

	gmtp_pr_func();

	if(gmtp_inter_skb_grow_tail(skb, sizeof(struct gmtp_hdr_reset)))
		return NF_DROP;
	gh = gmtp_hdr(skb);
	iph = ip_hdr(skb);

	skb_put(skb, sizeof(struct gmtp_hdr_reset));
	memcpy(gh, gh_reset, gmtp_hdr_len);

	swap(iph->saddr, iph->daddr);
	iph->tot_len = htons(skb->len);
	ip_send_check(iph);

	return NF_ACCEPT;
}


struct gmtp_hdr *gmtp_inter_make_close_hdr(struct sk_buff *skb)
{
	struct gmtp_hdr *gh = gmtp_hdr(skb);
	__u8 *transport_header;

	struct gmtp_hdr *gh_cpy;

	int gmtp_hdr_len = sizeof(struct gmtp_hdr);

	gmtp_pr_func();

	transport_header = kzalloc(gmtp_hdr_len, gfp_any());
	if(transport_header == NULL)
		return NULL;

	gh_cpy = (struct gmtp_hdr *)transport_header;
	memcpy(gh_cpy, gh, gmtp_hdr_len);

	gh_cpy->type = GMTP_PKT_CLOSE;
	gh_cpy->hdrlen = gmtp_hdr_len;
	gh_cpy->relay = 1;

	pr_info("%s (%u)\n", gmtp_packet_name(gh_cpy->type), gh_cpy->type);

	return gh_cpy;
}

/*
 * Add an ip header to a skbuff and send it out.
 * Based on netpoll_send_udp(...) (netpoll.c)
 */
struct sk_buff *gmtp_inter_build_pkt_len(struct sk_buff *skb_src, __be32 saddr,
		__be32 daddr, struct gmtp_hdr *gh_ref, int data_len,
		enum gmtp_inter_direction direction)
{
	struct net_device *dev = skb_src->dev;
	struct ethhdr *eth_src = eth_hdr(skb_src);
	struct iphdr *iph_src = ip_hdr(skb_src);
	struct sk_buff *skb;

	struct ethhdr *eth;
	struct iphdr *iph;
	struct gmtp_hdr *gh;
	int total_len, ip_len, gmtp_len;

	if(eth_src == NULL) {
		gmtp_print_warning("eth_src is NULL!");
		return NULL;
	}

	gmtp_len = data_len + gh_ref->hdrlen;
	ip_len = gmtp_len + sizeof(*iph_src);
	total_len = ip_len + LL_RESERVED_SPACE(dev);

	skb = alloc_skb(GMTP_MAX_HDR_LEN, GFP_ATOMIC);
	if(skb == NULL) {
		gmtp_print_warning("skb is null");
		return NULL;
	}

	skb_reserve(skb, GMTP_MAX_HDR_LEN);

	/* Build GMTP data */
	if(data_len > 0) {
		unsigned char *data = skb_push(skb, data_len);
		skb_reset_transport_header(skb);
		memcpy(data, gmtp_data(skb_src), data_len);
	}

	/* Build GMTP header */
	skb_push(skb, gh_ref->hdrlen);
	skb_reset_transport_header(skb);
	gh = gmtp_hdr(skb);
	memcpy(gh, gh_ref, gh_ref->hdrlen);

	/* Build the IP header. */
	skb_push(skb, sizeof(*iph));
	skb_reset_network_header(skb);
	iph = ip_hdr(skb);

	/* iph->version = 4; iph->ihl = 5; */
	put_unaligned(0x45, (unsigned char *)iph);
	iph->tos      = 0;
	iph->frag_off = 0;
	iph->ttl      = 64;
	iph->protocol = GMTP_IPPROTO;
	put_unaligned(saddr, &(iph->saddr));
	put_unaligned(daddr, &(iph->daddr));
	put_unaligned(htons(skb->len), &(iph->tot_len));
	ip_send_check(iph);

	eth = (struct ethhdr *) skb_push(skb, ETH_HLEN);
	skb_reset_mac_header(skb);
	skb->protocol = eth->h_proto = htons(ETH_P_IP);

	ether_addr_copy(eth->h_source, dev->dev_addr);
	switch(direction) {
	case GMTP_INTER_FORWARD:
		ether_addr_copy(eth->h_dest, eth_src->h_dest);
		break;
	case GMTP_INTER_BACKWARD:
		ether_addr_copy(eth->h_dest, eth_src->h_source);
		break;
	case GMTP_INTER_LOCAL:
		ether_addr_copy(eth->h_dest, eth->h_source);
		ether_addr_copy(eth->h_source, eth_src->h_dest);
		break;
	}
	skb->dev = dev;

	return skb;
}

struct sk_buff *gmtp_inter_build_pkt(struct sk_buff *skb_src, __be32 saddr,
		__be32 daddr, struct gmtp_hdr *gh_ref,
		enum gmtp_inter_direction direction)
{
	int data_len = 0;

	if(gh_ref->type == GMTP_PKT_DATA)
		data_len = gmtp_data_len(skb_src);

	return gmtp_inter_build_pkt_len(skb_src, saddr, daddr, gh_ref, data_len,
			direction);
}

void gmtp_inter_send_pkt(struct sk_buff *skb)
{
	int err = dev_queue_xmit(skb);
	if(err)
		gmtp_pr_error("Error %d trying send packet (%p)", err, skb);
}

void gmtp_inter_build_and_send_pkt(struct sk_buff *skb_src, __be32 saddr,
		__be32 daddr, struct gmtp_hdr *gh_ref,
		enum gmtp_inter_direction direction)
{
	struct sk_buff *skb = gmtp_inter_build_pkt(skb_src, saddr, daddr,
			gh_ref, direction);

	if(skb != NULL)
		gmtp_inter_send_pkt(skb);
}

void gmtp_inter_build_and_send_pkt_len(struct sk_buff *skb_src, __be32 saddr,
		__be32 daddr, struct gmtp_hdr *gh_ref, int data_len,
		enum gmtp_inter_direction direction)
{
	struct sk_buff *skb = gmtp_inter_build_pkt_len(skb_src, saddr, daddr,
			gh_ref, data_len, direction);

	if(skb != NULL)
		gmtp_inter_send_pkt(skb);
}

void gmtp_inter_build_and_send_skb(struct sk_buff *skb,
		enum gmtp_inter_direction direction)
{
	struct iphdr *iph = ip_hdr(skb);
	struct gmtp_hdr *gh = gmtp_hdr(skb);

	gmtp_inter_build_and_send_pkt(skb, iph->saddr, iph->daddr, gh, direction);
}

void gmtp_copy_hdr(struct sk_buff *skb, struct sk_buff *src_skb)
{
	struct gmtp_hdr *gh = gmtp_hdr(skb);
	struct gmtp_hdr *gh_src = gmtp_hdr(src_skb);

	if(gh->type == gh_src->type)
		memcpy(gh, gh_src, gh_src->hdrlen);
}

int gmtp_inter_make_register(struct sk_buff *skb)
{
	struct gmtp_hdr *gh = gmtp_hdr(skb);
	struct iphdr *iph = ip_hdr(skb);
	struct gmtp_hdr_register *gr;
	unsigned int skb_len = skb->len;
	int gmtp_hdr_len = sizeof(struct gmtp_hdr)
			+ sizeof(struct gmtp_hdr_register);

	gmtp_pr_func();

	/* Delete ACK specific header */
	skb_trim(skb, (skb_len - gmtp_packet_hdr_variable_len(gh->type)));

	if(gmtp_inter_skb_grow_tail(skb, sizeof(struct gmtp_hdr_register)))
		return NF_DROP;
	gh = gmtp_hdr(skb);
	iph = ip_hdr(skb);

	gh->type = GMTP_PKT_REGISTER;
	gh->hdrlen = gmtp_hdr_len;

	gr = (struct gmtp_hdr_register*)skb_put(skb,
			sizeof(struct gmtp_hdr_register));
	memcpy(gr->relay_id, gmtp_info->relay_id, GMTP_RELAY_ID_LEN);

	iph->ttl = 64;
	iph->tot_len = htons(skb->len);
	ip_send_check(iph);

	return NF_ACCEPT;
}

struct sk_buff *gmtp_inter_build_register(struct gmtp_inter_entry *entry)
{
	struct sk_buff *skb = alloc_skb(GMTP_MAX_HDR_LEN, GFP_ATOMIC);

	struct ethhdr *eth;
	struct iphdr *iph;
	struct gmtp_hdr *gh;
	struct gmtp_hdr_register *gr;

	struct net_device *dev_entry = entry->dev_in;
	int total_len, ip_len = 0;
	int gmtp_hdr_len = sizeof(struct gmtp_hdr)
					+ sizeof(struct gmtp_hdr_register);

	gmtp_pr_func();

	ip_len = gmtp_hdr_len + sizeof(struct iphdr);
	total_len = ip_len + LL_RESERVED_SPACE(dev_entry);
	skb_reserve(skb, total_len);

	gh = gmtp_zeroed_hdr(skb, gmtp_hdr_len);

	gh->version = GMTP_VERSION;
	gh->type = GMTP_PKT_REGISTER;
	gh->hdrlen = gmtp_hdr_len;
	gh->relay = 1;
	gh->seq = entry->seq;
	gh->dport = entry->media_port;
	gh->sport = entry->my_port;
	gh->server_rtt = entry->server_rtt;
	gh->transm_r = min_t(u32, gmtp_inter.ucc_rx, entry->rcv_tx_rate);
	memcpy(gh->flowname, entry->flowname, GMTP_FLOWNAME_LEN);

	gr = (struct gmtp_hdr_register*) gh + sizeof(struct gmtp_hdr);
	memcpy(gr->relay_id, gmtp_info->relay_id, GMTP_RELAY_ID_LEN);

	/* Build the IP header. */
	skb_push(skb, sizeof(struct iphdr));
	skb_reset_network_header(skb);
	iph = ip_hdr(skb);

	/* iph->version = 4; iph->ihl = 5; */
	put_unaligned(0x45, (unsigned char *)iph);
	iph->tos = 0;
	iph->frag_off = 0;
	iph->ttl = 64;
	iph->protocol = GMTP_IPPROTO;

	put_unaligned(entry->my_addr, &(iph->saddr));
	put_unaligned(entry->server_addr, &(iph->daddr));
	put_unaligned(htons(skb->len), &(iph->tot_len));
	ip_send_check(iph);

	skb_push(skb, ETH_HLEN);
	skb_reset_mac_header(skb);
	eth = eth_hdr(skb);
	skb->protocol = eth->h_proto = htons(ETH_P_IP);

	ether_addr_copy(eth->h_source, dev_entry->dev_addr);
	ether_addr_copy(eth->h_dest, entry->server_mac_addr);

	skb->dev = dev_entry;

	return skb;
}

struct sk_buff *gmtp_inter_build_ack(struct gmtp_inter_entry *entry)
{
	struct sk_buff *skb = alloc_skb(GMTP_MAX_HDR_LEN, GFP_ATOMIC);

	struct ethhdr *eth;
	struct iphdr *iph;
	struct gmtp_hdr *gh;
	struct gmtp_hdr_ack *gack;

	struct net_device *dev_entry = NULL;
	int gmtp_hdr_len = sizeof(struct gmtp_hdr) + sizeof(struct gmtp_hdr_ack);
	int total_len, ip_len = 0;

	dev_entry = entry->dev_in;

	ip_len = gmtp_hdr_len + sizeof(struct iphdr);
	total_len = ip_len + LL_RESERVED_SPACE(dev_entry);
	skb_reserve(skb, total_len);

	gh = gmtp_zeroed_hdr(skb, gmtp_hdr_len);

	gh->version = GMTP_VERSION;
	gh->type = GMTP_PKT_ACK;
	gh->hdrlen = gmtp_hdr_len;
	gh->relay = 1;
	gh->seq = entry->seq;
	gh->dport = entry->media_port;
	gh->sport = entry->my_port;
	gh->server_rtt = entry->server_rtt;
	gh->transm_r = min_t(u32, gmtp_inter.ucc_rx, entry->rcv_tx_rate);
	/*gh->transm_r = min(gmtp_inter.ucc_rx, entry->required_tx*3);*/
	/*gh->transm_r = 100000;*/
	memcpy(gh->flowname, entry->flowname, GMTP_FLOWNAME_LEN);

	gack = gmtp_hdr_ack(skb);
	gack->orig_tstamp = entry->last_data_tstamp;

	/* Build the IP header. */
	skb_push(skb, sizeof(struct iphdr));
	skb_reset_network_header(skb);
	iph = ip_hdr(skb);

	/* iph->version = 4; iph->ihl = 5; */
	put_unaligned(0x45, (unsigned char *)iph);
	iph->tos = 0;
	iph->frag_off = 0;
	iph->ttl = 64;
	iph->protocol = GMTP_IPPROTO;

	put_unaligned(entry->my_addr, &(iph->saddr));
	put_unaligned(entry->server_addr, &(iph->daddr));
	put_unaligned(htons(skb->len), &(iph->tot_len));
	ip_send_check(iph);

	/*print_gmtp_packet(iph, gh);*/

	skb_push(skb, ETH_HLEN);
	skb_reset_mac_header(skb);
	eth = eth_hdr(skb);
	skb->protocol = eth->h_proto = htons(ETH_P_IP);

	ether_addr_copy(eth->h_source, dev_entry->dev_addr);
	ether_addr_copy(eth->h_dest, entry->server_mac_addr);

	skb->dev = dev_entry;
	return skb;
}

