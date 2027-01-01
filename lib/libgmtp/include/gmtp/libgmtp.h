/* SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0 */
/*
 * libgmtp.h - public C API of the portable user-space GMTP-over-UDP
 * library (issue #64, ADR-0001, docs/spec/gmtp-over-udp.md Profile 1).
 *
 * ABI is versioned with GMTP_LIB_VERSION_* and the shared-library soname.
 * While the major number is 0 the ABI may still change; from 1.0 a major
 * bump is required for a breaking change.
 */
#ifndef GMTP_LIBGMTP_H
#define GMTP_LIBGMTP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GMTP_LIB_VERSION_MAJOR 0
#define GMTP_LIB_VERSION_MINOR 1
#define GMTP_LIB_VERSION_PATCH 0
#define GMTP_LIB_SONAME        0

/* Lab UDP port from the GMTP-over-UDP spec (tests and CI only). */
#define GMTP_LIB_LAB_PORT 61230

#define GMTP_LIB_FLOWNAME_LEN 16

/*
 * Error codes match enum gmtp_err in the HAL contract (gmtp_hal.h).
 * They are repeated here so applications can include only this header.
 * If both headers are included, the values must stay identical.
 */
#ifndef GMTP_ERR_DEFINED
#define GMTP_ERR_DEFINED
enum gmtp_err {
	GMTP_OK = 0,
	GMTP_ENOMEM = -1,
	GMTP_EINVAL = -2,
	GMTP_EAGAIN = -3,
	GMTP_ENOBUFS = -4,
	GMTP_EMSGSIZE = -5,
	GMTP_ENOTCONN = -6,
	GMTP_ECONNREFUSED = -7,
	GMTP_ECONNRESET = -8,
	GMTP_ETIMEDOUT = -9,
	GMTP_EPROTO = -10,
	GMTP_ENOTSUP = -11,
	GMTP_EADDRNOTAVAIL = -12,
	GMTP_EHOSTUNREACH = -13,
	GMTP_EBUSY = -14,
	GMTP_ENOENT = -15,
	GMTP_EEXIST = -16,
	GMTP_EIO = -17
};
#endif

/* Socket-option level and names (SOL_GMTP equivalents). */
#define GMTP_SOL_GMTP        1
#define GMTP_SO_FLOWNAME     1  /* uint8_t[16] */
#define GMTP_SO_RELAY        2  /* struct gmtp_lib_endpoint */
#define GMTP_SO_CUR_MSS      3  /* uint32_t, get only */
#define GMTP_SO_GMTP_SPORT   4  /* uint16_t, inner GMTP source port */
#define GMTP_SO_GMTP_DPORT   5  /* uint16_t, inner GMTP dest port */
#define GMTP_SO_UNICAST      6  /* int, 1 = request the unicast tree */
#define GMTP_SO_CCID            7  /* int, one CCID 0..0xFE */
#define GMTP_SO_CCID_PREF_LIST  8  /* uint8_t[1..8], preference order */
#define GMTP_SO_CC_PARAMS       9  /* struct gmtp_cc_params_user (88 octets) */

#define GMTP_SESSION_CONFIG_VERSION 1

struct gmtp_cc_params;   /* core/include/gmtp/cc.h */
struct gmtp_cc_metrics;  /* core/include/gmtp/cc.h */

typedef struct gmtp_session_config {
	uint32_t struct_size;            /* sizeof(gmtp_session_config_t) */
	uint32_t version;                /* GMTP_SESSION_CONFIG_VERSION */
	uint8_t  ccid_pref[8];           /* CCIDs in preference order */
	uint8_t  n_ccid_pref;            /* 0 = library default (CCID-0) */
	uint8_t  strict;                 /* as GMTP_CC_PREF_STRICT */
	uint8_t  ecn;                    /* 0 off, 1 classic, 2 L4S */
	uint8_t  reserved[5];            /* MUST be 0 */
	const struct gmtp_cc_params *cc_params; /* NULL = defaults */
	uint64_t media_rate;             /* B/s, 0 = unset */
	uint64_t max_tx_rate;            /* B/s, 0 = unlimited */
} gmtp_session_config_t;

struct gmtp_lib_endpoint {
	uint8_t family;     /* 4 or 6 */
	uint8_t reserved[3];
	uint32_t scope_id;
	uint8_t addr[16];
	uint16_t port;      /* UDP port, host order */
};

typedef struct gmtp_loop gmtp_loop;
typedef struct gmtp_socket gmtp_socket;

/*
 * Optional hooks so an external loop (GStreamer/GLib) can drive I/O.
 * fd is a POSIX fd or a Windows SOCKET cast to intptr_t.
 */
struct gmtp_loop_hooks {
	int (*add)(void *user, intptr_t fd, int want_read, int want_write,
		   void (*cb)(void *sock, int readable, int writable, int err),
		   void *sock);
	int (*mod)(void *user, intptr_t fd, int want_read, int want_write);
	int (*del)(void *user, intptr_t fd);
};

/* Library start-up (Winsock WSAStartup, no-op on POSIX). Call once. */
int gmtp_lib_init(void);
void gmtp_lib_shutdown(void);

void gmtp_lib_version(int *major, int *minor, int *patch);
const char *gmtp_lib_version_string(void);
const char *gmtp_lib_strerror(int err);

/* Event loop: the default backend is epoll, kqueue, WSAPoll or poll. */
gmtp_loop *gmtp_loop_new(void);
gmtp_loop *gmtp_loop_new_backend(const char *name);
gmtp_loop *gmtp_loop_new_external(const struct gmtp_loop_hooks *hooks,
				  void *user);
void gmtp_loop_free(gmtp_loop *loop);
int gmtp_loop_run(gmtp_loop *loop, int timeout_ms);
int gmtp_loop_wakeup(gmtp_loop *loop);
const char *gmtp_loop_backend_name(const gmtp_loop *loop);

gmtp_socket *gmtp_socket_new(gmtp_loop *loop);
void gmtp_session_config_init(gmtp_session_config_t *cfg);
gmtp_socket *gmtp_socket_new_with_config(gmtp_loop *loop,
					 const gmtp_session_config_t *cfg,
					 int *err);
/* Negotiated CCID (0..0xFE) once handshake+confirmation are done;
 * GMTP_ENOTCONN before that. Never returns a positive error. */
int gmtp_socket_get_ccid(const gmtp_socket *s);
int gmtp_socket_get_cc_info(const gmtp_socket *s, struct gmtp_cc_metrics *out);
void gmtp_socket_free(gmtp_socket *s);

/* host may be NULL (any), "127.0.0.1", "::1", or a hostname. port 0 = ephemeral. */
int gmtp_bind(gmtp_socket *s, const char *host, uint16_t port);
int gmtp_connect(gmtp_socket *s, const char *host, uint16_t port);
int gmtp_listen(gmtp_socket *s, int backlog);
gmtp_socket *gmtp_accept(gmtp_socket *s);

/* Bytes transferred, or a negative gmtp_err. */
int gmtp_send(gmtp_socket *s, const void *buf, size_t len);
int gmtp_recv(gmtp_socket *s, void *buf, size_t cap);

int gmtp_setsockopt(gmtp_socket *s, int opt, const void *val, size_t len);
int gmtp_getsockopt(gmtp_socket *s, int opt, void *val, size_t *len);

int gmtp_join_mcast(gmtp_socket *s, const char *group, uint16_t port,
		    const char *iface);
int gmtp_leave_mcast(gmtp_socket *s, const char *group, uint16_t port,
		     const char *iface);

int gmtp_getsockname(gmtp_socket *s, struct gmtp_lib_endpoint *ep);
int gmtp_getpeername(gmtp_socket *s, struct gmtp_lib_endpoint *ep);
int gmtp_set_nonblock(gmtp_socket *s, int nonblock);
int gmtp_set_recv_timeout(gmtp_socket *s, int timeout_ms);

#ifdef __cplusplus
}
#endif

#endif /* GMTP_LIBGMTP_H */
