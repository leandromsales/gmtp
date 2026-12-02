/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2007-2026 Leandro Melo de Sales <leandroal@gmail.com> */
#ifndef __GST_GMTP_SERVER_SINK_H__
#define __GST_GMTP_SERVER_SINK_H__

#include <gst/gst.h>
#include <gst/base/gstbasesink.h>
#include "gstgmtp.h"

G_BEGIN_DECLS

#define GST_TYPE_GMTP_SERVER_SINK (gst_gmtp_server_sink_get_type())
G_DECLARE_FINAL_TYPE (GstGMTPServerSink, gst_gmtp_server_sink, GST,
    GMTP_SERVER_SINK, GstBaseSink)

typedef struct
{
  GstGMTPConn *conn;
  guint mss;
  guint64 bytes;
  guint64 packets;
} GstGMTPClient;

struct _GstGMTPServerSink
{
  GstBaseSink element;

  /* properties */
  int port;
  GstGMTPSockOpts opts;
  gboolean wait_connections;
  gboolean closed;
  guint chunk_size;
  guint min_clients;

  /* state */
  GstGMTPConn *conn;
  GMutex lock;
  GCond cond;
  GList *clients;               /* GstGMTPClient*, protected by lock */
  GThread *accept_thread;
  gint stopping;                /* atomic */
  gint unlock;                  /* atomic */
  guint64 bytes_sent;
  guint64 packets_sent;
  guint64 buffers;
};

G_END_DECLS

#endif /* __GST_GMTP_SERVER_SINK_H__ */
