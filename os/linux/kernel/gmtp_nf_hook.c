/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gmtp_nf_hook.c - netfilter adapter for the Linux HAL (#71).
 *
 * Loops GMTP_HAL_REPEAT / NF_REPEAT inside the adapter (H6). Mainline
 * nf_hook_slow() has no NF_REPEAT case (WARN_ON_ONCE; the packet is
 * neither repeated nor freed), which is the warning every relay CLOSE
 * used to print (docs/architecture/multi-os.md section 6.12 and 15.2(c),
 * docs/platforms/linux-rt.md section 9).
 */
#include <linux/module.h>
#include <linux/skbuff.h>
#include <linux/netdevice.h>
#include <linux/netfilter.h>
#include <linux/netfilter_ipv4.h>
#include <linux/ip.h>
#include <linux/if_ether.h>
#include <linux/etherdevice.h>
#include <linux/if_arp.h>
#include <linux/inetdevice.h>
#include <linux/in.h>
#include <linux/inet.h>
#include <linux/igmp.h>
#include <linux/rtnetlink.h>
#include <linux/slab.h>
#include <net/ip.h>
#include <net/route.h>
#include <net/addrconf.h>
#include <net/inet_ecn.h>

#include <linux/gmtp.h>
#include "gmtp_linux_internal.h"

unsigned int gmtp_linux_nf_run(unsigned int (*fn)(void *priv,
						  struct sk_buff *skb,
						  const struct nf_hook_state *state),
			       void *priv, struct sk_buff *skb,
			       const struct nf_hook_state *state)
{
	unsigned int ret;
	unsigned int n = 0;

	if (!fn)
		return NF_ACCEPT;
	do {
		ret = fn(priv, skb, state);
		if (ret != NF_REPEAT)
			return ret;
		n++;
	} while (n < GMTP_HAL_REPEAT_MAX);

	pr_warn_once("gmtp: netfilter hook exceeded GMTP_HAL_REPEAT_MAX (%u); continuing as ACCEPT (H6)\n",
		     GMTP_HAL_REPEAT_MAX);
	return NF_ACCEPT;
}
EXPORT_SYMBOL_GPL(gmtp_linux_nf_run);

unsigned int gmtp_linux_nf_verdict(enum gmtp_hal_verdict v, struct sk_buff *skb)
{
	switch (v) {
	case GMTP_HAL_PASS:
	case GMTP_HAL_PASS_REWRITTEN:
		return NF_ACCEPT;
	case GMTP_HAL_DROP:
		kfree_skb(skb);
		return NF_DROP;
	case GMTP_HAL_CONSUMED:
		return NF_STOLEN;
	case GMTP_HAL_REPEAT:
		/* Must be looped by the adapter, never returned to nf_hook_slow. */
		pr_warn_once("gmtp: GMTP_HAL_REPEAT leaked to nf_verdict; treating as ACCEPT\n");
		return NF_ACCEPT;
	default:
		pr_warn_once("gmtp: unknown HAL verdict %d\n", (int)v);
		return NF_ACCEPT;
	}
}
EXPORT_SYMBOL_GPL(gmtp_linux_nf_verdict);

static void addr_from_ipv4(struct gmtp_hal_addr *a, __be32 addr)
{
	memset(a, 0, sizeof(*a));
	a->family = GMTP_HAL_AF_INET4;
	memcpy(a->bytes, &addr, 4);
}

static int ipv4_from_addr(const struct gmtp_hal_addr *a, __be32 *out)
{
	if (!a || !out)
		return GMTP_EINVAL;
	if (a->family != GMTP_HAL_AF_INET4)
		return GMTP_EADDRNOTAVAIL;
	memcpy(out, a->bytes, 4);
	return GMTP_OK;
}

void gmtp_linux_fill_hook_meta(struct sk_buff *skb,
			       enum gmtp_hal_hook_point point,
			       struct gmtp_hal_hook_meta *meta)
{
	struct iphdr *iph;
	struct ethhdr *eth;

	memset(meta, 0, sizeof(*meta));
	if (!skb || skb->protocol != htons(ETH_P_IP) ||
	    !pskb_may_pull(skb, sizeof(*iph)))
		return;
	iph = ip_hdr(skb);
	addr_from_ipv4(&meta->src, iph->saddr);
	addr_from_ipv4(&meta->dst, iph->daddr);
	meta->ip_proto = iph->protocol;
	meta->ttl = iph->ttl;
	meta->ecn = iph->tos & INET_ECN_MASK;
	meta->valid |= GMTP_HAL_HM_V_TTL;
	if (ipv4_is_multicast(iph->daddr))
		meta->flags |= GMTP_HAL_RX_F_MCAST;

	if (skb->dev &&
	    (point == GMTP_HAL_HOOK_PRE_ROUTING || point == GMTP_HAL_HOOK_LOCAL_IN)) {
		meta->ifindex_in = skb->dev->ifindex;
		meta->valid |= GMTP_HAL_HM_V_IFINDEX_IN;
	}
	if (skb->dev &&
	    (point == GMTP_HAL_HOOK_POST_ROUTING || point == GMTP_HAL_HOOK_LOCAL_OUT)) {
		meta->ifindex_out = skb->dev->ifindex;
		meta->valid |= GMTP_HAL_HM_V_IFINDEX_OUT;
	}

	if (skb_mac_header_was_set(skb) &&
	    skb->dev && skb->dev->type == ARPHRD_ETHER) {
		eth = eth_hdr(skb);
		meta->l2_len = ETH_ALEN;
		memcpy(meta->l2_src, eth->h_source, ETH_ALEN);
		memcpy(meta->l2_dst, eth->h_dest, ETH_ALEN);
		meta->valid |= GMTP_HAL_HM_V_L2;
	}
}
EXPORT_SYMBOL_GPL(gmtp_linux_fill_hook_meta);

int gmtp_linux_apply_hook_out(struct sk_buff *skb,
			      const struct gmtp_hal_hook_out *out)
{
	struct iphdr *iph;
	struct ethhdr *eth;
	__be32 addr;
	int err;

	if (!skb || !out || out->rewrite == 0)
		return GMTP_OK;
	if (skb_ensure_writable(skb, skb_network_offset(skb) + (int)sizeof(*iph)) != 0)
		return GMTP_ENOMEM;
	iph = ip_hdr(skb);

	if (out->rewrite & GMTP_HAL_RW_DST_ADDR) {
		err = ipv4_from_addr(&out->dst, &addr);
		if (err)
			return err;
		iph->daddr = addr;
	}
	if (out->rewrite & GMTP_HAL_RW_SRC_ADDR) {
		err = ipv4_from_addr(&out->src, &addr);
		if (err)
			return err;
		iph->saddr = addr;
	}
	if (out->rewrite & GMTP_HAL_RW_TTL)
		iph->ttl = out->ttl;
	iph->tot_len = htons(skb->len - skb_network_offset(skb));
	ip_send_check(iph);

	if ((out->rewrite & GMTP_HAL_RW_OIF) && out->ifindex_out) {
		struct net *net = skb->dev ? dev_net(skb->dev) : &init_net;
		struct net_device *dev = dev_get_by_index(net, out->ifindex_out);

		/* Honour RW_OIF. At PRE_ROUTING routing may still replace
		 * skb->dev later (H5); that is an adapter-documented limit. */
		if (dev) {
			skb->dev = dev;
			dev_put(dev);
		}
	}

	if ((out->rewrite & GMTP_HAL_RW_L2) && skb_mac_header_was_set(skb)) {
		u8 tmp[GMTP_HAL_LLADDR_MAX];

		eth = eth_hdr(skb);
		switch (out->l2) {
		case GMTP_HAL_L2_KEEP:
			break;
		case GMTP_HAL_L2_SRC_FROM_DST:
			ether_addr_copy(eth->h_source, eth->h_dest);
			break;
		case GMTP_HAL_L2_SWAP:
			ether_addr_copy(tmp, eth->h_source);
			ether_addr_copy(eth->h_source, eth->h_dest);
			ether_addr_copy(eth->h_dest, tmp);
			break;
		case GMTP_HAL_L2_SET_DST:
			if (out->l2_len != ETH_ALEN)
				return GMTP_EINVAL;
			ether_addr_copy(eth->h_dest, out->l2_dst);
			break;
		default:
			return GMTP_EINVAL;
		}
	}
	(void)out->encap_dport; /* RW_ENCAP_DPORT is a UDP-transport concern */
	return GMTP_OK;
}
EXPORT_SYMBOL_GPL(gmtp_linux_apply_hook_out);

/* ------------------------------------------------------------------ */
/* IPv4 raw transport ("linux-ip")                                     */
/* ------------------------------------------------------------------ */

struct gmtp_linux_hook {
	struct nf_hook_ops ops[4];
	gmtp_hal_hook_fn fn;
	void *arg;
	u32 point_mask;
	bool registered;
};

struct gmtp_linux_tp {
	struct gmtp_linux_hook hook;
};

static enum gmtp_hal_hook_point hooknum_to_point(unsigned int hooknum)
{
	switch (hooknum) {
	case NF_INET_PRE_ROUTING:
		return GMTP_HAL_HOOK_PRE_ROUTING;
	case NF_INET_LOCAL_IN:
		return GMTP_HAL_HOOK_LOCAL_IN;
	case NF_INET_LOCAL_OUT:
		return GMTP_HAL_HOOK_LOCAL_OUT;
	default:
		return GMTP_HAL_HOOK_POST_ROUTING;
	}
}

static unsigned int gmtp_linux_nf_hal_cb(void *priv, struct sk_buff *skb,
					 const struct nf_hook_state *state)
{
	struct gmtp_linux_hook *h = priv;
	gmtp_hal_pkt_t *pkt;
	struct gmtp_hal_hook_meta meta;
	struct gmtp_hal_hook_out out;
	enum gmtp_hal_hook_point point = hooknum_to_point(state->hook);
	enum gmtp_hal_verdict v;
	unsigned int n = 0;
	unsigned int nf;

	if (!h || !h->fn)
		return NF_ACCEPT;
	if (!pskb_may_pull(skb, skb_transport_offset(skb) + 1))
		return NF_ACCEPT;

	/* Present the GMTP header at skb->data for the core (P1). */
	if (skb_transport_offset(skb) > 0)
		skb_pull(skb, skb_transport_offset(skb));

	pkt = gmtp_linux_pkt_wrap(skb, false, true);
	if (!pkt)
		return NF_DROP;

	gmtp_linux_fill_hook_meta(skb, point, &meta);
	gmtp_linux_hook_pkt_begin(pkt);

	do {
		memset(&out, 0, sizeof(out));
		v = h->fn(h->arg, point, pkt, &meta, &out);
		if (v == GMTP_HAL_PASS_REWRITTEN || v == GMTP_HAL_REPEAT) {
			if (out.rewrite)
				gmtp_linux_apply_hook_out(skb, &out);
		}
		if (v != GMTP_HAL_REPEAT)
			break;
		n++;
	} while (n < GMTP_HAL_REPEAT_MAX);

	if (v == GMTP_HAL_REPEAT) {
		pr_warn_once("gmtp: HAL hook exceeded GMTP_HAL_REPEAT_MAX; continuing as PASS (H6)\n");
		v = GMTP_HAL_PASS;
	}

	gmtp_linux_hook_pkt_end(pkt);
	if (v == GMTP_HAL_CONSUMED && gmtp_linux_pkt_owned(pkt)) {
		/* Core took the packet; keep the handle, do not touch the skb. */
		nf = NF_STOLEN;
	} else {
		gmtp_linux_pkt_unwrap(pkt);
		nf = gmtp_linux_nf_verdict(v, skb);
	}
	/* Restore the network header if we pulled and still own the skb. */
	if (nf != NF_STOLEN && nf != NF_DROP &&
	    skb->data != skb_network_header(skb) &&
	    skb_network_header(skb) >= skb->head &&
	    skb_network_header(skb) < skb->data)
		skb_push(skb, (unsigned int)(skb->data - skb_network_header(skb)));
	return nf;
}

static size_t linux_ip_tx_headroom(void *tp)
{
	(void)tp;
	return 14 + 20; /* Ethernet + IPv4 */
}

static int linux_ip_tx(void *tp, gmtp_hal_pkt_t *pkt,
		       const struct gmtp_hal_tx_meta *meta)
{
	struct sk_buff *skb;
	struct iphdr *iph;
	__be32 saddr, daddr;
	int err;

	(void)tp;
	if (!pkt || !meta)
		return GMTP_EINVAL;
	skb = gmtp_linux_pkt_skb(pkt);
	if (!skb)
		return GMTP_EINVAL;
	err = ipv4_from_addr(&meta->dst, &daddr);
	if (err)
		return err;
	if (meta->src.family == GMTP_HAL_AF_INET4)
		ipv4_from_addr(&meta->src, &saddr);
	else
		saddr = 0;

	if (!gmtp_hal_pkt_push(pkt, sizeof(*iph))) {
		gmtp_hal_pkt_free(pkt);
		return GMTP_EMSGSIZE;
	}
	iph = (struct iphdr *)skb->data;
	memset(iph, 0, sizeof(*iph));
	iph->version = 4;
	iph->ihl = 5;
	iph->ttl = meta->ttl ? meta->ttl : 64;
	iph->protocol = GMTP_IPPROTO;
	iph->saddr = saddr;
	iph->daddr = daddr;
	if (meta->flags & GMTP_HAL_TX_F_ECN)
		iph->tos = (iph->tos & ~INET_ECN_MASK) |
			   (meta->ecn & INET_ECN_MASK);
	iph->tot_len = htons(skb->len);
	ip_send_check(iph);
	skb_reset_network_header(skb);

	if (meta->ifindex) {
		struct net_device *dev = dev_get_by_index(&init_net, meta->ifindex);

		if (dev) {
			skb->dev = dev;
			dev_put(dev);
		}
	}

	/* Consume the handle: ip_local_out takes the skb. */
	(void)gmtp_linux_pkt_steal(pkt);

	err = ip_local_out(&init_net, NULL, skb);
	if (err && err != 1)
		return GMTP_EIO;
	return GMTP_OK;
}

static int linux_ip_route_lookup(void *tp, const struct gmtp_hal_addr *dst,
				 struct gmtp_hal_route *out)
{
	struct rtable *rt;
	__be32 daddr;
	int err;

	(void)tp;
	if (!dst || !out)
		return GMTP_EINVAL;
	err = ipv4_from_addr(dst, &daddr);
	if (err)
		return err;
	rt = ip_route_output(&init_net, daddr, 0, 0, 0, RT_SCOPE_UNIVERSE);
	if (IS_ERR(rt))
		return GMTP_EHOSTUNREACH;
	memset(out, 0, sizeof(*out));
	if (rt->dst.dev) {
		__be32 saddr = inet_select_addr(rt->dst.dev, daddr, RT_SCOPE_UNIVERSE);

		addr_from_ipv4(&out->src, saddr);
		out->ifindex = rt->dst.dev->ifindex;
	}
	out->mtu = dst_mtu(&rt->dst);
	ip_rt_put(rt);
	return GMTP_OK;
}

static int linux_ip_iface_addr(void *tp, uint32_t ifindex, uint8_t family,
			       struct gmtp_hal_addr *out)
{
	struct net_device *dev;
	struct in_device *in_dev;
	__be32 addr = 0;

	(void)tp;
	if (!out)
		return GMTP_EINVAL;
	if (family != GMTP_HAL_AF_INET4 && family != 0)
		return GMTP_ENOTSUP;
	dev = dev_get_by_index(&init_net, ifindex);
	if (!dev)
		return GMTP_ENOENT;
	rcu_read_lock();
	in_dev = __in_dev_get_rcu(dev);
	if (in_dev) {
		const struct in_ifaddr *ifa;

		in_dev_for_each_ifa_rcu(ifa, in_dev) {
			addr = ifa->ifa_local;
			break;
		}
	}
	rcu_read_unlock();
	dev_put(dev);
	if (!addr)
		return GMTP_EADDRNOTAVAIL;
	addr_from_ipv4(out, addr);
	return GMTP_OK;
}

static int linux_ip_mcast_join(void *tp, const struct gmtp_hal_addr *group,
			       uint32_t ifindex)
{
	(void)tp;
	(void)group;
	(void)ifindex;
	/* ip_mc_join_group() needs a struct sock; the kernel GMTP path
	 * already joins through gmtp_mc_join_worker. Used when the core
	 * drives membership itself. */
	return GMTP_ENOTSUP;
}

static int linux_ip_mcast_leave(void *tp, const struct gmtp_hal_addr *group,
				uint32_t ifindex)
{
	(void)tp;
	(void)group;
	(void)ifindex;
	return GMTP_ENOTSUP;
}

static int linux_ip_hook_register(void *tp, uint32_t point_mask,
				  gmtp_hal_hook_fn fn, void *arg)
{
	struct gmtp_linux_tp *t = tp;
	static const unsigned int hooknums[] = {
		NF_INET_PRE_ROUTING, NF_INET_LOCAL_IN,
		NF_INET_LOCAL_OUT, NF_INET_POST_ROUTING
	};
	int i, n = 0, err;

	if (!t || !fn || point_mask == 0)
		return GMTP_EINVAL;
	if (t->hook.registered)
		return GMTP_EEXIST;
	t->hook.fn = fn;
	t->hook.arg = arg;
	t->hook.point_mask = point_mask;
	for (i = 0; i < 4; i++) {
		if (!(point_mask & GMTP_HAL_HOOK_MASK(i)))
			continue;
		t->hook.ops[n].hook = gmtp_linux_nf_hal_cb;
		t->hook.ops[n].hooknum = hooknums[i];
		t->hook.ops[n].pf = PF_INET;
		t->hook.ops[n].priority = NF_IP_PRI_FIRST;
		t->hook.ops[n].priv = &t->hook;
		err = nf_register_net_hook(&init_net, &t->hook.ops[n]);
		if (err) {
			while (n-- > 0)
				nf_unregister_net_hook(&init_net, &t->hook.ops[n]);
			return GMTP_EIO;
		}
		n++;
	}
	t->hook.registered = true;
	return GMTP_OK;
}

static void linux_ip_hook_unregister(void *tp, gmtp_hal_hook_fn fn, void *arg)
{
	struct gmtp_linux_tp *t = tp;
	int i;

	(void)fn;
	(void)arg;
	if (!t || !t->hook.registered)
		return;
	for (i = 0; i < 4; i++) {
		if (t->hook.ops[i].hook)
			nf_unregister_net_hook(&init_net, &t->hook.ops[i]);
	}
	/* H1: nf_unregister_net_hook() waits for in-flight hooks. */
	memset(&t->hook, 0, sizeof(t->hook));
}

const struct gmtp_hal_transport_ops gmtp_linux_ip_tp_ops = {
	.version = GMTP_HAL_VERSION,
	.size = sizeof(struct gmtp_hal_transport_ops),
	.kind = GMTP_HAL_TP_IP_RAW,
	.caps = GMTP_HAL_TP_CAP_MCAST | GMTP_HAL_TP_CAP_ONPATH_HOOKS |
		GMTP_HAL_TP_CAP_NONLOCAL_SRC | GMTP_HAL_TP_CAP_L2_REUSE |
		GMTP_HAL_TP_CAP_HOOK_REWRITE | GMTP_HAL_TP_CAP_ECN,
	.name = "linux-ip",
	.tx_headroom = linux_ip_tx_headroom,
	.tx = linux_ip_tx,
	.route_lookup = linux_ip_route_lookup,
	.iface_addr = linux_ip_iface_addr,
	.mcast_join = linux_ip_mcast_join,
	.mcast_leave = linux_ip_mcast_leave,
	.hook_register = linux_ip_hook_register,
	.hook_unregister = linux_ip_hook_unregister,
};
EXPORT_SYMBOL_GPL(gmtp_linux_ip_tp_ops);
