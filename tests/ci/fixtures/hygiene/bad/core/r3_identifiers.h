/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef GMTP_R3_IDENTIFIERS_H
#define GMTP_R3_IDENTIFIERS_H
struct sk_buff;
void *kmalloc(unsigned long size, int flags);
void *memcpy(void *d, const void *s, unsigned long n);
int pr_notice(const char *fmt, ...);
void bh_lock_sock(void *sk);
void get_random_bytes(void *buf, int len);
#endif /* GMTP_R3_IDENTIFIERS_H */
