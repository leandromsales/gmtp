/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
/*
 * Event-loop multiplexer for libgmtp (#64).
 *
 * Default backend:
 *   Linux/Android  epoll
 *   Apple/FreeBSD  kqueue
 *   Windows        WSAPoll (the name "iocp" is accepted as an alias;
 *                  a true IOCP overlapped path is a later increment)
 *   other POSIX    poll
 *
 * gmtp_loop_new_backend() only accepts a name that is actually available
 * on this build. External-loop hooks let GStreamer/GLib drive I/O.
 */
#include "gmtp/libgmtp.h"
#include "loop_priv.h"
#include "os_udp.h"

#include <stdlib.h>
#include <string.h>

#if defined(__linux__)
#include <sys/epoll.h>
#include <unistd.h>
#define GMTP_LOOP_DEFAULT "epoll"
#define GMTP_LOOP_HAS_EPOLL 1
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__NetBSD__) || \
	defined(__OpenBSD__) || defined(__DragonFly__)
#include <sys/types.h>
#include <sys/event.h>
#include <unistd.h>
#define GMTP_LOOP_DEFAULT "kqueue"
#define GMTP_LOOP_HAS_KQUEUE 1
#elif defined(_WIN32)
#define GMTP_LOOP_DEFAULT "wsapoll"
#define GMTP_LOOP_HAS_WSAPOLL 1
#else
#define GMTP_LOOP_DEFAULT "poll"
#endif

#ifndef GMTP_LOOP_HAS_EPOLL
#define GMTP_LOOP_HAS_EPOLL 0
#endif
#ifndef GMTP_LOOP_HAS_KQUEUE
#define GMTP_LOOP_HAS_KQUEUE 0
#endif
#ifndef GMTP_LOOP_HAS_WSAPOLL
#define GMTP_LOOP_HAS_WSAPOLL 0
#endif

struct gmtp_loop {
	const char *name;
	gmtp_socket **socks;
	unsigned n, cap;
	int stop;
	int external;
	int refs;
	struct gmtp_loop_hooks hooks;
	void *user;
};

static int name_is(const char *a, const char *b)
{
	return a && b && strcmp(a, b) == 0;
}

static int backend_available(const char *name)
{
	if (name_is(name, "poll"))
		return 1;
	if (name_is(name, "epoll"))
		return GMTP_LOOP_HAS_EPOLL;
	if (name_is(name, "kqueue"))
		return GMTP_LOOP_HAS_KQUEUE;
	if (name_is(name, "wsapoll") || name_is(name, "iocp"))
		return GMTP_LOOP_HAS_WSAPOLL;
	return 0;
}

static const char *canonical_name(const char *name)
{
	if (name_is(name, "iocp"))
		return "wsapoll";
	return name;
}

void gmtp_loop_retain(gmtp_loop *loop)
{
	if (loop)
		loop->refs++;
}

void gmtp_loop_release(gmtp_loop *loop)
{
	if (!loop)
		return;
	if (--loop->refs > 0)
		return;
	free(loop->socks);
	free(loop);
}

gmtp_loop *gmtp_loop_new_backend(const char *name)
{
	gmtp_loop *l;

	if (!name || !name[0])
		name = GMTP_LOOP_DEFAULT;
	if (!backend_available(name))
		return 0;
	l = (gmtp_loop *)calloc(1, sizeof(*l));
	if (!l)
		return 0;
	l->name = canonical_name(name);
	l->refs = 1;
	return l;
}

gmtp_loop *gmtp_loop_new(void)
{
	return gmtp_loop_new_backend(GMTP_LOOP_DEFAULT);
}

gmtp_loop *gmtp_loop_new_external(const struct gmtp_loop_hooks *hooks, void *user)
{
	gmtp_loop *l;

	if (!hooks)
		return 0;
	l = gmtp_loop_new_backend("poll");
	if (!l)
		return 0;
	l->external = 1;
	l->hooks = *hooks;
	l->user = user;
	l->name = "external";
	return l;
}

void gmtp_loop_free(gmtp_loop *loop)
{
	gmtp_loop_release(loop);
}

int gmtp_loop_register(gmtp_loop *loop, gmtp_socket *s)
{
	gmtp_socket **nbuf;

	if (!loop || !s)
		return GMTP_EINVAL;
	if (loop->n == loop->cap) {
		unsigned cap = loop->cap ? loop->cap * 2u : 8u;
		nbuf = (gmtp_socket **)realloc(loop->socks, cap * sizeof(*nbuf));
		if (!nbuf)
			return GMTP_ENOMEM;
		loop->socks = nbuf;
		loop->cap = cap;
	}
	loop->socks[loop->n++] = s;
	if (loop->external && loop->hooks.add) {
		intptr_t fd = gmtp_socket_os_handle(s);
		if (fd >= 0)
			loop->hooks.add(loop->user, fd, 1, 0, 0, s);
	}
	return GMTP_OK;
}

int gmtp_loop_unregister(gmtp_loop *loop, gmtp_socket *s)
{
	unsigned i;

	if (!loop || !s)
		return GMTP_EINVAL;
	for (i = 0; i < loop->n; i++) {
		if (loop->socks[i] == s) {
			if (loop->external && loop->hooks.del)
				loop->hooks.del(loop->user, gmtp_socket_os_handle(s));
			loop->socks[i] = loop->socks[loop->n - 1];
			loop->n--;
			return GMTP_OK;
		}
	}
	return GMTP_ENOENT;
}

/* Unique OS handles only: a listener and its accepted children share one
 * UDP socket, and epoll/kqueue reject a second ADD of the same fd. The
 * first socket in the list owns the wait; gmtp_socket_on_readable
 * dispatches to the matching child. */
static unsigned unique_handles(const gmtp_loop *loop, intptr_t *handles,
			       gmtp_socket **owners, unsigned cap)
{
	unsigned i, n = 0, j, skip;

	for (i = 0; i < loop->n && n < cap; i++) {
		intptr_t h = gmtp_socket_os_handle(loop->socks[i]);
		if (h < 0)
			continue;
		skip = 0;
		for (j = 0; j < n; j++) {
			if (handles[j] == h) {
				skip = 1;
				break;
			}
		}
		if (skip)
			continue;
		handles[n] = h;
		if (owners)
			owners[n] = loop->socks[i];
		n++;
	}
	return n;
}

#if GMTP_LOOP_HAS_EPOLL
static int loop_run_epoll(gmtp_loop *loop, int timeout_ms)
{
	intptr_t *handles;
	gmtp_socket **owners;
	struct epoll_event ev, evs[64];
	unsigned i, n, idx;
	int ep, rc, got;

	n = loop->n;
	if (n == 0)
		return GMTP_OK;
	handles = (intptr_t *)calloc(n, sizeof(*handles));
	owners = (gmtp_socket **)calloc(n, sizeof(*owners));
	if (!handles || !owners) {
		free(handles);
		free(owners);
		return GMTP_ENOMEM;
	}
	n = unique_handles(loop, handles, owners, n);
	ep = epoll_create1(0);
	if (ep < 0) {
		free(handles);
		free(owners);
		return GMTP_EIO;
	}
	for (i = 0; i < n; i++) {
		memset(&ev, 0, sizeof(ev));
		ev.events = EPOLLIN;
		ev.data.u32 = (uint32_t)i;
		if (epoll_ctl(ep, EPOLL_CTL_ADD, (int)handles[i], &ev) != 0) {
			close(ep);
			free(handles);
			free(owners);
			return GMTP_EIO;
		}
	}
	got = epoll_wait(ep, evs, 64, timeout_ms);
	close(ep);
	if (got < 0) {
		free(handles);
		free(owners);
		return GMTP_EIO;
	}
	rc = (got == 0) ? GMTP_OK : GMTP_OK;
	for (i = 0; i < (unsigned)got && !loop->stop; i++) {
		idx = evs[i].data.u32;
		if (idx < n)
			gmtp_socket_on_readable(owners[idx]);
	}
	free(handles);
	free(owners);
	(void)rc;
	return GMTP_OK;
}
#endif

#if GMTP_LOOP_HAS_KQUEUE
static int loop_run_kqueue(gmtp_loop *loop, int timeout_ms)
{
	intptr_t *handles;
	gmtp_socket **owners;
	struct kevent *ch, evs[64];
	struct timespec ts, *tsp = 0;
	unsigned i, n, idx;
	int kq, got;

	n = loop->n;
	if (n == 0)
		return GMTP_OK;
	handles = (intptr_t *)calloc(n, sizeof(*handles));
	owners = (gmtp_socket **)calloc(n, sizeof(*owners));
	ch = (struct kevent *)calloc(n, sizeof(*ch));
	if (!handles || !owners || !ch) {
		free(handles);
		free(owners);
		free(ch);
		return GMTP_ENOMEM;
	}
	n = unique_handles(loop, handles, owners, n);
	kq = kqueue();
	if (kq < 0) {
		free(handles);
		free(owners);
		free(ch);
		return GMTP_EIO;
	}
	for (i = 0; i < n; i++)
		EV_SET(&ch[i], (uintptr_t)handles[i], EVFILT_READ, EV_ADD, 0, 0,
		       (void *)(uintptr_t)i);
	if (n && kevent(kq, ch, (int)n, 0, 0, 0) < 0) {
		close(kq);
		free(handles);
		free(owners);
		free(ch);
		return GMTP_EIO;
	}
	if (timeout_ms >= 0) {
		ts.tv_sec = timeout_ms / 1000;
		ts.tv_nsec = (long)(timeout_ms % 1000) * 1000000L;
		tsp = &ts;
	}
	got = kevent(kq, 0, 0, evs, 64, tsp);
	close(kq);
	if (got < 0) {
		free(handles);
		free(owners);
		free(ch);
		return GMTP_EIO;
	}
	for (i = 0; i < (unsigned)got && !loop->stop; i++) {
		idx = (unsigned)(uintptr_t)evs[i].udata;
		if (idx < n)
			gmtp_socket_on_readable(owners[idx]);
	}
	free(handles);
	free(owners);
	free(ch);
	return GMTP_OK;
}
#endif

static int loop_run_poll(gmtp_loop *loop, int timeout_ms)
{
	intptr_t *handles;
	gmtp_socket **owners;
	int *ready;
	unsigned i, n;
	int rc;

	n = loop->n;
	if (n == 0)
		return GMTP_OK;
	handles = (intptr_t *)calloc(n, sizeof(*handles));
	owners = (gmtp_socket **)calloc(n, sizeof(*owners));
	ready = (int *)calloc(n, sizeof(*ready));
	if (!handles || !owners || !ready) {
		free(handles);
		free(owners);
		free(ready);
		return GMTP_ENOMEM;
	}
	n = unique_handles(loop, handles, owners, n);
	if (n == 0) {
		free(handles);
		free(owners);
		free(ready);
		return GMTP_OK;
	}
	rc = gmtp_os_poll_handles(handles, n, ready, timeout_ms);
	if (rc == GMTP_OK) {
		for (i = 0; i < n && !loop->stop; i++) {
			if (ready[i])
				gmtp_socket_on_readable(owners[i]);
		}
	}
	free(handles);
	free(owners);
	free(ready);
	if (rc == GMTP_ETIMEDOUT)
		return GMTP_OK;
	return rc;
}

static void loop_tick_timers(gmtp_loop *loop)
{
	unsigned i;

	for (i = 0; i < loop->n && !loop->stop; i++)
		gmtp_socket_on_timer(loop->socks[i]);
}

int gmtp_loop_run(gmtp_loop *loop, int timeout_ms)
{
	int rc;

	if (!loop)
		return GMTP_EINVAL;
	if (loop->external)
		return GMTP_ENOTSUP;
	loop->stop = 0;
	if (name_is(loop->name, "epoll")) {
#if GMTP_LOOP_HAS_EPOLL
		rc = loop_run_epoll(loop, timeout_ms);
		loop_tick_timers(loop);
		return rc;
#endif
	}
	if (name_is(loop->name, "kqueue")) {
#if GMTP_LOOP_HAS_KQUEUE
		rc = loop_run_kqueue(loop, timeout_ms);
		loop_tick_timers(loop);
		return rc;
#endif
	}
	rc = loop_run_poll(loop, timeout_ms);
	loop_tick_timers(loop);
	return rc;
}

int gmtp_loop_wakeup(gmtp_loop *loop)
{
	if (!loop)
		return GMTP_EINVAL;
	loop->stop = 1;
	return GMTP_OK;
}

const char *gmtp_loop_backend_name(const gmtp_loop *loop)
{
	return loop ? loop->name : "";
}
