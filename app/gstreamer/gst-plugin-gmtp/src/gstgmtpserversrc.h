/* SPDX-License-Identifier: AGPL-3.0-only */
/* Copyright (C) 2007-2026 Leandro Melo de Sales <leandroal@gmail.com> */
#ifndef __GST_GMTP_SERVER_SRC_H__
#define __GST_GMTP_SERVER_SRC_H__

#include <gst/gst.h>
#include <gst/base/gstpushsrc.h>
#include "gstgmtp.h"

G_BEGIN_DECLS

#define GST_TYPE_GMTP_SERVER_SRC (gst_gmtp_server_src_get_type())
G_DECLARE_FINAL_TYPE (GstGMTPServerSrc, gst_gmtp_server_src, GST,
    GMTP_SERVER_SRC, GstPushSrc)

struct _GstGMTPServerSrc
{
  GstPushSrc element;

  /* properties */
  int port;
  GstGMTPSockOpts opts;
  gboolean closed;
  GstCaps *caps;
  guint idle_timeout;

  /* state */
  GstGMTPConn *conn;             /* listening socket */
  GstGMTPConn *client;           /* the one accepted client */
  gint unlock;                  /* atomic */
  guint64 bytes_received;
  guint64 packets_received;
};

G_END_DECLS

#endif /* __GST_GMTP_SERVER_SRC_H__ */
