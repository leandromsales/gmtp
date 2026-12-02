/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2007-2026 Leandro Melo de Sales <leandroal@gmail.com> */
#ifndef __GST_GMTP_CLIENT_SINK_H__
#define __GST_GMTP_CLIENT_SINK_H__

#include <gst/gst.h>
#include <gst/base/gstbasesink.h>
#include "gstgmtp.h"

G_BEGIN_DECLS

#define GST_TYPE_GMTP_CLIENT_SINK (gst_gmtp_client_sink_get_type())
G_DECLARE_FINAL_TYPE (GstGMTPClientSink, gst_gmtp_client_sink, GST,
    GMTP_CLIENT_SINK, GstBaseSink)

struct _GstGMTPClientSink
{
  GstBaseSink element;

  /* properties */
  int port;
  gchar *host;
  GstGMTPSockOpts opts;
  gboolean closed;
  guint chunk_size;
  guint connect_retries;

  /* state */
  GstGMTPConn *conn;
  guint mss;
  gint unlock;                  /* atomic */
  guint64 bytes_sent;
  guint64 packets_sent;
};

G_END_DECLS

#endif /* __GST_GMTP_CLIENT_SINK_H__ */
