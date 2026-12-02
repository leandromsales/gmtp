// SPDX-License-Identifier: GPL-2.0
/* Sizes of the native objects behind gmtp_hal.h opaque storage (PR #127). */
#include <linux/module.h>
#include <linux/timer.h>
#include <linux/hrtimer.h>
#include <linux/spinlock.h>
#include <linux/mutex.h>
#include <linux/workqueue.h>
#include <net/sock.h>

const unsigned long gmtp_hal_probe_sizes[] __used = {
	0x47485053UL,
	sizeof(struct timer_list), sizeof(spinlock_t), sizeof(rwlock_t),
	sizeof(struct work_struct), sizeof(struct delayed_work),
	sizeof(struct mutex), sizeof(struct hrtimer), sizeof(raw_spinlock_t),
	sizeof(socket_lock_t),
	__alignof__(struct timer_list), __alignof__(spinlock_t),
	__alignof__(struct work_struct),
};
MODULE_LICENSE("GPL");
