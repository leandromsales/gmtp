// SPDX-License-Identifier: GPL-2.0-only
/*
 * False-positive traps: this comment names sk_buff, kmalloc(), free(),
 * printf("%d"), spin_lock_bh and IPPROTO_GMTP 254, and the path of this
 * file contains a space.
 */
#include "gmtp_hal.h"
#include "gmtp/proto.h"

struct gmtp_fx_ops {
	void (*free)(void *p);
	int width;
};

struct gmtp_fx_state {
	struct gmtp_fx_ops *ops;
	struct gmtp_fx_ops inl;
	uint32_t flags;
};

struct gmtp_fx_big {
	uint8_t b[256];
};

int gmtp_fx_step(struct gmtp_fx_state *s, int ev);
void gmtp_fx_copy(struct gmtp_fx_big *d, const struct gmtp_fx_big *src);

static const char gmtp_fx_msg[] = "kfree(skb) and jiffies in a string";

/* A const table of function pointers is not mutable state (R9-data). */
static void gmtp_fx_noop(void *p) { (void)p; }
static const struct gmtp_fx_ops gmtp_fx_table = { gmtp_fx_noop, 1 };

int gmtp_fx_step(struct gmtp_fx_state *s, int ev)
{
	int r = 0;

	switch (ev) {
	case GMTP_IPPROTO_IANA: r = 1; break;
	case GMTP_IPPROTO_COMPAT: return 4;
	default: r = ev > 0 ? 2 : 3; break;
	}
	if (!s)
		goto out;
	if (s->ops)
		s->ops->free(s);
	s->inl.free(s);
	r += (int)gmtp_hal_caps();
out:
	return r + gmtp_fx_msg[0] + '"' + gmtp_fx_table.width;
}

void gmtp_fx_copy(struct gmtp_fx_big *d, const struct gmtp_fx_big *src)
{
	*d = *src;
}
