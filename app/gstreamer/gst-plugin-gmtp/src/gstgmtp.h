/* SPDX-License-Identifier: AGPL-3.0-only */
/*
 * gst-plugin-gmtp: shared socket helpers for the GMTP elements.
 *
 * Copyright (C) 2007-2026 Leandro Melo de Sales <leandroal@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License version 3 as
 * published by the Free Software Foundation. See COPYING.AGPL-3.0 at the
 * root of the repository.
 */

#ifndef __GST_GMTP_H__
#define __GST_GMTP_H__

#include <gst/gst.h>

G_BEGIN_DECLS

#define GMTP_FLOWNAME_LEN             16
#define GMTP_BACKLOG                  64
#define GMTP_DEFAULT_PORT             5001
#define GMTP_DEFAULT_HOST             "127.0.0.1"
#define GMTP_DEFAULT_SOCK_FD          -1
#define GMTP_DEFAULT_CLOSED           TRUE
#define GMTP_DEFAULT_WAIT_CONNECTIONS FALSE
#define GMTP_DEFAULT_FLOWNAME         "1234567812345678"
#define GMTP_DEFAULT_MAX_TX_RATE      0     /* 0: leave the backend default */
#define GMTP_DEFAULT_MEDIA_RATE       0     /* 0: leave the backend default */
/* 1316 bytes = 7 MPEG-TS packets of 188 bytes, below the 1400-byte cap. */
#define GMTP_DEFAULT_CHUNK_SIZE       1316
#define GMTP_MAX_CHUNK_SIZE           1400
#define GMTP_DEFAULT_MIN_CLIENTS      1
#define GMTP_DEFAULT_IDLE_TIMEOUT     0     /* seconds, 0: wait forever */
#define GMTP_DEFAULT_CONNECT_RETRIES  30
#define GMTP_RECV_BUF_SIZE            2048  /* larger than any GMTP MSS */
#define GMTP_POLL_MS                  100

/**
 * GstGMTPTransport:
 * @GST_GMTP_TRANSPORT_AUTO: Try the Linux kernel socket (SOCK_GMTP) when
 *     this build includes that backend and no #GstGMTPSockOpts.relay is
 *     set; otherwise use libgmtp (GMTP-over-UDP).
 * @GST_GMTP_TRANSPORT_KERNEL: Linux kernel GMTP sockets only.
 * @GST_GMTP_TRANSPORT_UDP: Portable libgmtp (GMTP-over-UDP) only.
 */
typedef enum
{
  GST_GMTP_TRANSPORT_AUTO = 0,
  GST_GMTP_TRANSPORT_KERNEL,
  GST_GMTP_TRANSPORT_UDP
} GstGMTPTransport;

#define GST_TYPE_GMTP_TRANSPORT (gst_gmtp_transport_get_type ())
GType gst_gmtp_transport_get_type (void);

typedef struct _GstGMTPConn GstGMTPConn;

/* Per-socket options every element applies before bind/connect. */
typedef struct
{
  gchar *flowname;              /* up to 16 bytes, zero padded */
  guint max_tx_rate;            /* bytes/s, 0 = backend default */
  guint media_rate;             /* bytes/s, 0 = backend default */
  GstGMTPTransport transport;
  gchar *relay;                 /* "host:port" of a GMTP-over-UDP relay, or empty */
} GstGMTPSockOpts;

GST_DEBUG_CATEGORY_EXTERN (gmtp_debug);

/* Connection handle (kernel fd or libgmtp socket). */
GstGMTPConn *gst_gmtp_conn_listen (GstElement * element, int port,
    const GstGMTPSockOpts * o);
GstGMTPConn *gst_gmtp_conn_accept (GstElement * element, GstGMTPConn * listen,
    gint timeout_ms);
GstGMTPConn *gst_gmtp_conn_connect (GstElement * element, const gchar * host,
    int port, guint retries, volatile gint * unlock,
    const GstGMTPSockOpts * o);
void gst_gmtp_conn_close (GstElement * element, GstGMTPConn ** conn);
guint gst_gmtp_conn_mss (GstElement * element, GstGMTPConn * conn);
int gst_gmtp_conn_native_fd (const GstGMTPConn * conn);
GstGMTPTransport gst_gmtp_conn_transport (const GstGMTPConn * conn);
const gchar *gst_gmtp_conn_errstr (const GstGMTPConn * conn);

/* Reads one GMTP datagram. Returns GST_FLOW_OK with a buffer,
 * GST_FLOW_EOS on orderly close or idle timeout, GST_FLOW_FLUSHING when
 * *unlock becomes TRUE, GST_FLOW_ERROR on socket errors. */
GstFlowReturn gst_gmtp_conn_read_buffer (GstElement * element,
    GstGMTPConn * conn, guint idle_timeout_s, gboolean have_data,
    volatile gint * unlock, GstBuffer ** buf);

/* Sends buffer in chunks of at most min(chunk, MSS, 1400) bytes. Returns
 * the number of datagrams sent, or -1 on error. */
gssize gst_gmtp_conn_send_chunks (GstElement * element, GstGMTPConn * conn,
    const guint8 * data, gsize size, guint chunk, guint64 * bytes_out);

void gst_gmtp_sockopts_clear (GstGMTPSockOpts * o);
void gst_gmtp_sockopts_init (GstGMTPSockOpts * o);

/* Property ids 1..5 are reserved for the common options in every element. */
enum
{
  GMTP_PROP_0,
  GMTP_PROP_FLOWNAME,
  GMTP_PROP_MAX_TX_RATE,
  GMTP_PROP_MEDIA_RATE,
  GMTP_PROP_TRANSPORT,
  GMTP_PROP_RELAY,
  GMTP_PROP_LAST_COMMON
};

void gst_gmtp_install_sockopt_properties (GObjectClass * klass);
gboolean gst_gmtp_sockopts_set_property (GstGMTPSockOpts * o, guint prop_id,
    const GValue * value);
gboolean gst_gmtp_sockopts_get_property (const GstGMTPSockOpts * o,
    guint prop_id, GValue * value);

G_END_DECLS

#endif /* __GST_GMTP_H__ */
