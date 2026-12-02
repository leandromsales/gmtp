/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2007-2026 Leandro Melo de Sales <leandroal@gmail.com> */
#ifndef __GST_GMTP_BACKEND_H__
#define __GST_GMTP_BACKEND_H__

#include "gstgmtp.h"

#ifdef HAVE_LIBGMTP
#include <gmtp/libgmtp.h>
#endif

G_BEGIN_DECLS

struct _GstGMTPConn
{
  GstGMTPTransport kind;
#ifdef HAVE_GMTP_KERNEL
  int fd;
#endif
#ifdef HAVE_LIBGMTP
  gmtp_socket *sock;
  GMutex *lock;
  gboolean own_lock;
  int last_err;
#endif
};

GstGMTPConn *gst_gmtp_conn_alloc (GstGMTPTransport kind);

#ifdef HAVE_GMTP_KERNEL
gboolean gst_gmtp_kernel_probe (void);
GstGMTPConn *gst_gmtp_kernel_listen (GstElement * element, int port,
    const GstGMTPSockOpts * o);
GstGMTPConn *gst_gmtp_kernel_accept (GstElement * element,
    GstGMTPConn * listen, gint timeout_ms);
GstGMTPConn *gst_gmtp_kernel_connect (GstElement * element, const gchar * host,
    int port, guint retries, volatile gint * unlock,
    const GstGMTPSockOpts * o);
void gst_gmtp_kernel_close (GstElement * element, GstGMTPConn * conn);
guint gst_gmtp_kernel_mss (GstElement * element, GstGMTPConn * conn);
GstFlowReturn gst_gmtp_kernel_read_buffer (GstElement * element,
    GstGMTPConn * conn, guint idle_timeout_s, gboolean have_data,
    volatile gint * unlock, GstBuffer ** buf);
gssize gst_gmtp_kernel_send_chunks (GstElement * element, GstGMTPConn * conn,
    const guint8 * data, gsize size, guint chunk, guint64 * bytes_out);
#endif

#ifdef HAVE_LIBGMTP
GstGMTPConn *gst_gmtp_udp_listen (GstElement * element, int port,
    const GstGMTPSockOpts * o);
GstGMTPConn *gst_gmtp_udp_accept (GstElement * element, GstGMTPConn * listen,
    gint timeout_ms);
GstGMTPConn *gst_gmtp_udp_connect (GstElement * element, const gchar * host,
    int port, guint retries, volatile gint * unlock,
    const GstGMTPSockOpts * o);
void gst_gmtp_udp_close (GstElement * element, GstGMTPConn * conn);
guint gst_gmtp_udp_mss (GstElement * element, GstGMTPConn * conn);
GstFlowReturn gst_gmtp_udp_read_buffer (GstElement * element,
    GstGMTPConn * conn, guint idle_timeout_s, gboolean have_data,
    volatile gint * unlock, GstBuffer ** buf);
gssize gst_gmtp_udp_send_chunks (GstElement * element, GstGMTPConn * conn,
    const guint8 * data, gsize size, guint chunk, guint64 * bytes_out);
#endif

G_END_DECLS

#endif /* __GST_GMTP_BACKEND_H__ */
