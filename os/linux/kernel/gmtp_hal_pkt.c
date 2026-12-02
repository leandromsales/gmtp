/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * gmtp_hal_pkt.c - sk_buff packet-buffer HAL for the Linux kernel (#71).
 *
 * The core-private 32-byte CB lives in this handle, not in skb->cb, so a
 * borrowed hook packet does not collide with IPCB (H4, section 15.2(d)).
 */
#include <linux/module.h>
#include <linux/skbuff.h>
#include <linux/slab.h>
#include <linux/gfp.h>
#include <linux/bug.h>
#include <linux/percpu.h>
#include <net/checksum.h>
#include <linux/in.h>

#include "gmtp_hal.h"
#include "gmtp_linux_internal.h"

struct gmtp_hal_pkt {
	struct sk_buff *skb;
	u8 owned;     /* core owns the sk_buff */
	u8 borrowed;  /* hook argument; cb() returns NULL until take() */
	u8 core_cb[GMTP_HAL_PKT_CB_SIZE];
};

/* The borrowed packet of the hook running on this CPU, for take() (H3). */
static DEFINE_PER_CPU(gmtp_hal_pkt_t *, gmtp_linux_hook_pkt);

void gmtp_linux_hook_pkt_begin(gmtp_hal_pkt_t *pkt)
{
	__this_cpu_write(gmtp_linux_hook_pkt, pkt);
}

void gmtp_linux_hook_pkt_end(gmtp_hal_pkt_t *pkt)
{
	if (__this_cpu_read(gmtp_linux_hook_pkt) == pkt)
		__this_cpu_write(gmtp_linux_hook_pkt, NULL);
}

gmtp_hal_pkt_t *gmtp_linux_pkt_wrap(struct sk_buff *skb, bool owned, bool borrowed)
{
	gmtp_hal_pkt_t *pkt;

	if (!skb)
		return NULL;
	pkt = kmalloc(sizeof(*pkt), GFP_ATOMIC);
	if (!pkt) {
		if (owned)
			kfree_skb(skb);
		return NULL;
	}
	pkt->skb = skb;
	pkt->owned = owned ? 1 : 0;
	pkt->borrowed = borrowed ? 1 : 0;
	memset(pkt->core_cb, 0, sizeof(pkt->core_cb));
	return pkt;
}

struct sk_buff *gmtp_linux_pkt_skb(const gmtp_hal_pkt_t *pkt)
{
	return pkt ? pkt->skb : NULL;
}

bool gmtp_linux_pkt_owned(const gmtp_hal_pkt_t *pkt)
{
	return pkt && pkt->owned;
}

struct sk_buff *gmtp_linux_pkt_steal(gmtp_hal_pkt_t *pkt)
{
	struct sk_buff *skb;

	if (!pkt)
		return NULL;
	skb = pkt->skb;
	pkt->skb = NULL;
	kfree(pkt);
	return skb;
}

/* Drop the handle only. The sk_buff stays with the stack (borrowed, not taken). */
void gmtp_linux_pkt_unwrap(gmtp_hal_pkt_t *pkt)
{
	if (!pkt)
		return;
	pkt->skb = NULL;
	kfree(pkt);
}

static bool pkt_private(const gmtp_hal_pkt_t *pkt)
{
	return pkt && pkt->skb && !skb_cloned(pkt->skb);
}

static gfp_t alloc_gfp(unsigned int flags)
{
	gfp_t gfp = (flags & GMTP_HAL_ALLOC_MAY_SLEEP) ? GFP_KERNEL : GFP_ATOMIC;

	if (flags & GMTP_HAL_ALLOC_ZERO)
		gfp |= __GFP_ZERO;
	return gfp;
}

gmtp_hal_pkt_t *gmtp_hal_pkt_alloc(size_t headroom, size_t len, unsigned int flags)
{
	struct sk_buff *skb;
	gmtp_hal_pkt_t *pkt;
	size_t total;

	if (headroom > 0xffff || len > 0xffff)
		return NULL;
	total = headroom + len;
	skb = alloc_skb((unsigned int)total, alloc_gfp(flags));
	if (!skb)
		return NULL;
	skb_reserve(skb, (int)headroom);
	if (len)
		skb_put(skb, (unsigned int)len);
	if (flags & GMTP_HAL_ALLOC_ZERO)
		memset(skb->data, 0, len);
	pkt = gmtp_linux_pkt_wrap(skb, true, false);
	if (!pkt)
		return NULL; /* wrap frees the skb when owned */
	return pkt;
}
EXPORT_SYMBOL_GPL(gmtp_hal_pkt_alloc);

void gmtp_hal_pkt_free(gmtp_hal_pkt_t *pkt)
{
	if (!pkt)
		return;
	if (pkt->borrowed && !pkt->owned) {
		/* Never free a borrowed hook packet (H3). */
		WARN_ONCE(1, "gmtp: gmtp_hal_pkt_free on a borrowed packet\n");
		return;
	}
	if (pkt->skb)
		kfree_skb(pkt->skb);
	pkt->skb = NULL;
	kfree(pkt);
}
EXPORT_SYMBOL_GPL(gmtp_hal_pkt_free);

gmtp_hal_pkt_t *gmtp_hal_pkt_clone(gmtp_hal_pkt_t *pkt, unsigned int flags)
{
	struct sk_buff *skb;
	gmtp_hal_pkt_t *out;

	if (!pkt || !pkt->skb)
		return NULL;
	skb = skb_clone(pkt->skb, alloc_gfp(flags));
	if (!skb)
		return NULL;
	out = gmtp_linux_pkt_wrap(skb, true, false);
	if (!out)
		return NULL;
	memcpy(out->core_cb, pkt->core_cb, sizeof(out->core_cb));
	return out;
}
EXPORT_SYMBOL_GPL(gmtp_hal_pkt_clone);

gmtp_hal_pkt_t *gmtp_hal_pkt_copy(const gmtp_hal_pkt_t *pkt, unsigned int flags)
{
	struct sk_buff *skb;
	gmtp_hal_pkt_t *out;

	if (!pkt || !pkt->skb)
		return NULL;
	skb = skb_copy(pkt->skb, alloc_gfp(flags));
	if (!skb)
		return NULL;
	out = gmtp_linux_pkt_wrap(skb, true, false);
	if (!out)
		return NULL;
	memcpy(out->core_cb, pkt->core_cb, sizeof(out->core_cb));
	return out;
}
EXPORT_SYMBOL_GPL(gmtp_hal_pkt_copy);

uint8_t *gmtp_hal_pkt_make_writable(gmtp_hal_pkt_t *pkt, size_t n,
				    unsigned int flags)
{
	(void)flags;
	if (!pkt || !pkt->skb)
		return NULL;
	if (n > pkt->skb->len)
		return NULL;
	if (skb_ensure_writable(pkt->skb, (unsigned int)n) != 0)
		return NULL;
	return pkt->skb->data;
}
EXPORT_SYMBOL_GPL(gmtp_hal_pkt_make_writable);

int gmtp_hal_pkt_take(gmtp_hal_pkt_t *pkt)
{
	if (!pkt || pkt != __this_cpu_read(gmtp_linux_hook_pkt))
		return GMTP_EINVAL;
	if (!pkt->borrowed || pkt->owned)
		return GMTP_EINVAL;
	pkt->owned = 1;
	pkt->borrowed = 0;
	memset(pkt->core_cb, 0, sizeof(pkt->core_cb));
	return GMTP_OK;
}
EXPORT_SYMBOL_GPL(gmtp_hal_pkt_take);

size_t gmtp_hal_pkt_len(const gmtp_hal_pkt_t *pkt)
{
	return pkt && pkt->skb ? pkt->skb->len : 0;
}
EXPORT_SYMBOL_GPL(gmtp_hal_pkt_len);

size_t gmtp_hal_pkt_headroom(const gmtp_hal_pkt_t *pkt)
{
	return pkt && pkt->skb ? (size_t)skb_headroom(pkt->skb) : 0;
}
EXPORT_SYMBOL_GPL(gmtp_hal_pkt_headroom);

size_t gmtp_hal_pkt_tailroom(const gmtp_hal_pkt_t *pkt)
{
	return pkt && pkt->skb ? (size_t)skb_tailroom(pkt->skb) : 0;
}
EXPORT_SYMBOL_GPL(gmtp_hal_pkt_tailroom);

uint8_t *gmtp_hal_pkt_contig(gmtp_hal_pkt_t *pkt, size_t n)
{
	if (!pkt || !pkt->skb)
		return NULL;
	if (n > pkt->skb->len)
		return NULL;
	if (!pskb_may_pull(pkt->skb, (unsigned int)n))
		return NULL;
	return pkt->skb->data;
}
EXPORT_SYMBOL_GPL(gmtp_hal_pkt_contig);

uint8_t *gmtp_hal_pkt_push(gmtp_hal_pkt_t *pkt, size_t n)
{
	if (!pkt_private(pkt))
		return NULL;
	if (n > (size_t)skb_headroom(pkt->skb))
		return NULL; /* P4: never overrun (skb_push would BUG) */
	return skb_push(pkt->skb, (unsigned int)n);
}
EXPORT_SYMBOL_GPL(gmtp_hal_pkt_push);

uint8_t *gmtp_hal_pkt_pull(gmtp_hal_pkt_t *pkt, size_t n)
{
	if (!pkt || !pkt->skb)
		return NULL;
	if (n > pkt->skb->len)
		return NULL;
	if (!pskb_may_pull(pkt->skb, (unsigned int)n))
		return NULL;
	return skb_pull(pkt->skb, (unsigned int)n);
}
EXPORT_SYMBOL_GPL(gmtp_hal_pkt_pull);

uint8_t *gmtp_hal_pkt_put(gmtp_hal_pkt_t *pkt, size_t n)
{
	if (!pkt_private(pkt))
		return NULL;
	if (n > (size_t)skb_tailroom(pkt->skb))
		return NULL; /* P4 */
	return skb_put(pkt->skb, (unsigned int)n);
}
EXPORT_SYMBOL_GPL(gmtp_hal_pkt_put);

int gmtp_hal_pkt_trim(gmtp_hal_pkt_t *pkt, size_t len)
{
	if (!pkt || !pkt->skb)
		return GMTP_EINVAL;
	if (len > pkt->skb->len)
		return GMTP_EINVAL;
	skb_trim(pkt->skb, (unsigned int)len);
	return GMTP_OK;
}
EXPORT_SYMBOL_GPL(gmtp_hal_pkt_trim);

int gmtp_hal_pkt_copy_out(const gmtp_hal_pkt_t *pkt, size_t offset,
			  void *dst, size_t len)
{
	if (!pkt || !pkt->skb || !dst)
		return GMTP_EINVAL;
	if (offset > pkt->skb->len || len > pkt->skb->len - offset)
		return GMTP_EINVAL;
	if (skb_copy_bits(pkt->skb, (int)offset, dst, (int)len) != 0)
		return GMTP_EINVAL;
	return GMTP_OK;
}
EXPORT_SYMBOL_GPL(gmtp_hal_pkt_copy_out);

int gmtp_hal_pkt_copy_in(gmtp_hal_pkt_t *pkt, size_t offset,
			 const void *src, size_t len)
{
	if (!pkt || !pkt->skb || !src)
		return GMTP_EINVAL;
	if (offset > pkt->skb->len || len > pkt->skb->len - offset)
		return GMTP_EINVAL;
	if (!pkt_private(pkt) &&
	    skb_ensure_writable(pkt->skb, (unsigned int)(offset + len)) != 0)
		return GMTP_EINVAL;
	if (skb_store_bits(pkt->skb, (int)offset, src, (int)len) != 0)
		return GMTP_EINVAL;
	return GMTP_OK;
}
EXPORT_SYMBOL_GPL(gmtp_hal_pkt_copy_in);

void *gmtp_hal_pkt_cb(gmtp_hal_pkt_t *pkt)
{
	if (!pkt)
		return NULL;
	/* P5 / H4: borrowed hook packets keep IPCB in skb->cb. */
	if (pkt->borrowed && !pkt->owned)
		return NULL;
	return pkt->core_cb;
}
EXPORT_SYMBOL_GPL(gmtp_hal_pkt_cb);

/* C2: bit 32 of the partial sum records that the next byte is odd-positioned. */
#define GMTP_LINUX_CSUM_ODD ((gmtp_hal_csum_t)1ull << 32)

static gmtp_hal_csum_t csum_add_bytes(const void *buf, size_t len,
				      gmtp_hal_csum_t st)
{
	const uint8_t *p = buf;
	__wsum sum = (__wsum)(uint32_t)st;
	bool odd = (st & GMTP_LINUX_CSUM_ODD) != 0;

	if (odd && len) {
		sum = csum_add(sum, (__wsum)(*p));
		p++;
		len--;
		odd = false;
	}
	if (len) {
		sum = csum_partial(p, (int)len, sum);
		odd = (len & 1) != 0;
	}
	return ((odd ? GMTP_LINUX_CSUM_ODD : 0) | (gmtp_hal_csum_t)(__force u32)sum);
}

gmtp_hal_csum_t gmtp_hal_pkt_csum(const gmtp_hal_pkt_t *pkt, size_t offset,
				  size_t len, gmtp_hal_csum_t sum)
{
	uint8_t tmp[256];
	size_t done = 0;

	if (!pkt || !pkt->skb)
		return sum;
	if (offset > pkt->skb->len || len > pkt->skb->len - offset)
		return sum;
	/* Linear fast path. */
	if (skb_headlen(pkt->skb) >= offset + len)
		return csum_add_bytes(pkt->skb->data + offset, len, sum);
	while (done < len) {
		size_t chunk = len - done;

		if (chunk > sizeof(tmp))
			chunk = sizeof(tmp);
		if (skb_copy_bits(pkt->skb, (int)(offset + done), tmp, (int)chunk) != 0)
			break;
		sum = csum_add_bytes(tmp, chunk, sum);
		done += chunk;
	}
	return sum;
}
EXPORT_SYMBOL_GPL(gmtp_hal_pkt_csum);

gmtp_hal_csum_t gmtp_hal_csum_buf(const void *buf, size_t len,
				  gmtp_hal_csum_t sum)
{
	if (!buf && len)
		return sum;
	return csum_add_bytes(buf, len, sum);
}
EXPORT_SYMBOL_GPL(gmtp_hal_csum_buf);

uint16_t gmtp_hal_csum_fold(gmtp_hal_csum_t st)
{
	/* C3: folded 16-bit one's-complement sum, NOT complemented (the
	 * on-wire field is the bitwise complement of this value). Linux
	 * csum_fold() complements, so fold by hand like the HAL mock. */
	u32 s = (u32)st;

	while (s >> 16)
		s = (s & 0xffffu) + (s >> 16);
	return (uint16_t)s;
}
EXPORT_SYMBOL_GPL(gmtp_hal_csum_fold);
