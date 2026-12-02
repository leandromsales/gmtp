/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2007-2026 Leandro Melo de Sales <leandroal@gmail.com> */
#ifndef __GST_GMTP_CLIENT_SRC_H__
#define __GST_GMTP_CLIENT_SRC_H__

#include <gst/gst.h>
#include <gst/base/gstpushsrc.h>
#include "gstgmtp.h"

G_BEGIN_DECLS

#define GST_TYPE_GMTP_CLIENT_SRC (gst_gmtp_client_src_get_type())
G_DECLARE_FINAL_TYPE (GstGMTPClientSrc, gst_gmtp_client_src, GST,
    GMTP_CLIENT_SRC, GstPushSrc)

struct _GstGMTPClientSrc
{
  GstPushSrc element;

  /* properties */
  int port;
  gchar *host;
  GstGMTPSockOpts opts;
  gboolean closed;
  GstCaps *caps;
  guint idle_timeout;
  guint connect_retries;

  /* state */
  GstGMTPConn *conn;
  gint unlock;                  /* atomic */
  guint64 bytes_received;
  guint64 packets_received;
};

G_END_DECLS

#endif /* __GST_GMTP_CLIENT_SRC_H__ */
