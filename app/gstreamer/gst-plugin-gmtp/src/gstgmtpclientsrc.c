/* SPDX-License-Identifier: AGPL-3.0-only */
/*
 * gmtpclientsrc: Receive data as a client over GMTP
 *
 * Copyright (C) 2007-2026 Leandro Melo de Sales <leandroal@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License version 3 as
 * published by the Free Software Foundation. See COPYING.AGPL-3.0 at the
 * root of the repository.
 */

/**
 * SECTION:element-gmtpclientsrc
 *
 * Connects to a GMTP server (gmtpserversink) over the Linux kernel socket
 * or portable libgmtp (GMTP-over-UDP) and pushes what it receives.
 *
 * |[
 * gst-launch-1.0 gmtpclientsrc host=10.10.1.2 port=5001 ! tsdemux ! ...
 * ]|
 *
 * Each GMTP datagram becomes one buffer. The element is a live source in
 * TIME format with do-timestamp, so every buffer carries a PTS taken from
 * the pipeline clock at arrival. Set the caps property (for example
 * video/mpegts,systemstream=true,packetsize=188) to push a CAPS event so
 * downstream can negotiate without typefinding. EOS is sent when the peer
 * closes the connection or, if idle-timeout is set, after that many
 * seconds without data once the stream has started.
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "gstgmtpclientsrc.h"

GST_DEBUG_CATEGORY_STATIC (gmtpclientsrc_debug);
#define GST_CAT_DEFAULT gmtpclientsrc_debug

enum
{
  PROP_PORT = GMTP_PROP_LAST_COMMON,
  PROP_HOST,
  PROP_CONNECT_RETRIES,
  PROP_CLOSED,
  PROP_CAPS,
  PROP_IDLE_TIMEOUT,
  PROP_BYTES_RECEIVED,
  PROP_PACKETS_RECEIVED
};

enum
{
  SIGNAL_CONNECTED,
  LAST_SIGNAL
};
static guint signals[LAST_SIGNAL];

static GstStaticPadTemplate srctemplate = GST_STATIC_PAD_TEMPLATE ("src",
    GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);

G_DEFINE_TYPE (GstGMTPClientSrc, gst_gmtp_client_src, GST_TYPE_PUSH_SRC);

static GstCaps *
gst_gmtp_client_src_getcaps (GstBaseSrc * bsrc, GstCaps * filter)
{
  GstGMTPClientSrc *src = GST_GMTP_CLIENT_SRC (bsrc);
  GstCaps *caps;

  GST_OBJECT_LOCK (src);
  caps = src->caps ? gst_caps_ref (src->caps) : gst_caps_new_any ();
  GST_OBJECT_UNLOCK (src);
  if (filter) {
    GstCaps *tmp = gst_caps_intersect_full (filter, caps,
        GST_CAPS_INTERSECT_FIRST);
    gst_caps_unref (caps);
    caps = tmp;
  }
  return caps;
}

static gboolean
gst_gmtp_client_src_start (GstBaseSrc * bsrc)
{
  GstGMTPClientSrc *src = GST_GMTP_CLIENT_SRC (bsrc);

  g_atomic_int_set (&src->unlock, 0);
  src->bytes_received = src->packets_received = 0;
  src->conn = gst_gmtp_conn_connect (GST_ELEMENT (src), src->host, src->port,
      src->connect_retries, &src->unlock, &src->opts);
  if (!src->conn)
    return FALSE;
  g_signal_emit (src, signals[SIGNAL_CONNECTED], 0,
      gst_gmtp_conn_native_fd (src->conn));
  return TRUE;
}

static gboolean
gst_gmtp_client_src_stop (GstBaseSrc * bsrc)
{
  GstGMTPClientSrc *src = GST_GMTP_CLIENT_SRC (bsrc);

  GST_INFO_OBJECT (src, "stopping: %" G_GUINT64_FORMAT " datagrams, %"
      G_GUINT64_FORMAT " bytes received", src->packets_received,
      src->bytes_received);
  if (src->closed)
    gst_gmtp_conn_close (GST_ELEMENT (src), &src->conn);
  return TRUE;
}

static gboolean
gst_gmtp_client_src_unlock (GstBaseSrc * bsrc)
{
  g_atomic_int_set (&GST_GMTP_CLIENT_SRC (bsrc)->unlock, 1);
  return TRUE;
}

static gboolean
gst_gmtp_client_src_unlock_stop (GstBaseSrc * bsrc)
{
  g_atomic_int_set (&GST_GMTP_CLIENT_SRC (bsrc)->unlock, 0);
  return TRUE;
}

static GstFlowReturn
gst_gmtp_client_src_create (GstPushSrc * psrc, GstBuffer ** outbuf)
{
  GstGMTPClientSrc *src = GST_GMTP_CLIENT_SRC (psrc);
  GstFlowReturn ret;

  ret = gst_gmtp_conn_read_buffer (GST_ELEMENT (src), src->conn,
      src->idle_timeout, src->packets_received > 0, &src->unlock, outbuf);
  if (ret == GST_FLOW_OK) {
    src->packets_received++;
    src->bytes_received += gst_buffer_get_size (*outbuf);
    if (src->packets_received == 1)
      GST_INFO_OBJECT (src, "first GMTP datagram received (%" G_GSIZE_FORMAT
          " bytes)", gst_buffer_get_size (*outbuf));
  }
  return ret;
}

static void
gst_gmtp_client_src_set_property (GObject * object, guint prop_id, const GValue * value,
    GParamSpec * pspec)
{
  GstGMTPClientSrc *src = GST_GMTP_CLIENT_SRC (object);

  if (gst_gmtp_sockopts_set_property (&src->opts, prop_id, value))
    return;
  switch (prop_id) {
    case PROP_PORT:
      src->port = g_value_get_int (value);
      break;
    case PROP_HOST:
      g_free (src->host);
      src->host = g_value_dup_string (value);
      if (!src->host)
        src->host = g_strdup (GMTP_DEFAULT_HOST);
      break;
    case PROP_CONNECT_RETRIES:
      src->connect_retries = g_value_get_uint (value);
      break;
    case PROP_CLOSED:
      src->closed = g_value_get_boolean (value);
      break;
    case PROP_CAPS:{
      const GstCaps *c = gst_value_get_caps (value);
      GstCaps *nc = c ? gst_caps_copy (c) : NULL;
      GST_OBJECT_LOCK (src);
      gst_caps_replace (&src->caps, nc);
      GST_OBJECT_UNLOCK (src);
      if (nc)
        gst_caps_unref (nc);
      gst_pad_mark_reconfigure (GST_BASE_SRC_PAD (src));
      break;
    }
    case PROP_IDLE_TIMEOUT:
      src->idle_timeout = g_value_get_uint (value);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
  }
}

static void
gst_gmtp_client_src_get_property (GObject * object, guint prop_id, GValue * value,
    GParamSpec * pspec)
{
  GstGMTPClientSrc *src = GST_GMTP_CLIENT_SRC (object);

  if (gst_gmtp_sockopts_get_property (&src->opts, prop_id, value))
    return;
  switch (prop_id) {
    case PROP_PORT:
      g_value_set_int (value, src->port);
      break;
    case PROP_HOST:
      g_value_set_string (value, src->host);
      break;
    case PROP_CONNECT_RETRIES:
      g_value_set_uint (value, src->connect_retries);
      break;
    case PROP_CLOSED:
      g_value_set_boolean (value, src->closed);
      break;
    case PROP_CAPS:
      GST_OBJECT_LOCK (src);
      gst_value_set_caps (value, src->caps);
      GST_OBJECT_UNLOCK (src);
      break;
    case PROP_IDLE_TIMEOUT:
      g_value_set_uint (value, src->idle_timeout);
      break;
    case PROP_BYTES_RECEIVED:
      g_value_set_uint64 (value, src->bytes_received);
      break;
    case PROP_PACKETS_RECEIVED:
      g_value_set_uint64 (value, src->packets_received);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
  }
}

static void
gst_gmtp_client_src_finalize (GObject * object)
{
  GstGMTPClientSrc *src = GST_GMTP_CLIENT_SRC (object);

  gst_caps_replace (&src->caps, NULL);
  gst_gmtp_sockopts_clear (&src->opts);
  g_free (src->host);
  G_OBJECT_CLASS (gst_gmtp_client_src_parent_class)->finalize (object);
}

static void
gst_gmtp_client_src_init (GstGMTPClientSrc * src)
{
  src->port = GMTP_DEFAULT_PORT;
  src->closed = GMTP_DEFAULT_CLOSED;
  src->idle_timeout = GMTP_DEFAULT_IDLE_TIMEOUT;
  src->host = g_strdup (GMTP_DEFAULT_HOST);
  src->conn = NULL;
  src->connect_retries = GMTP_DEFAULT_CONNECT_RETRIES;
  gst_gmtp_sockopts_init (&src->opts);
  gst_base_src_set_live (GST_BASE_SRC (src), TRUE);
  gst_base_src_set_format (GST_BASE_SRC (src), GST_FORMAT_TIME);
  gst_base_src_set_do_timestamp (GST_BASE_SRC (src), TRUE);
}

static void
gst_gmtp_client_src_class_init (GstGMTPClientSrcClass * klass)
{
  GObjectClass *gobject_class = G_OBJECT_CLASS (klass);
  GstElementClass *element_class = GST_ELEMENT_CLASS (klass);
  GstBaseSrcClass *bs = GST_BASE_SRC_CLASS (klass);
  GstPushSrcClass *ps = GST_PUSH_SRC_CLASS (klass);

  gobject_class->set_property = gst_gmtp_client_src_set_property;
  gobject_class->get_property = gst_gmtp_client_src_get_property;
  gobject_class->finalize = gst_gmtp_client_src_finalize;

  gst_gmtp_install_sockopt_properties (gobject_class);
  g_object_class_install_property (gobject_class, PROP_PORT,
      g_param_spec_int ("port", "Port", "Port of the GMTP server", 0, 65535,
          GMTP_DEFAULT_PORT, G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_HOST,
      g_param_spec_string ("host", "Host", "GMTP server host or IPv4 address",
          GMTP_DEFAULT_HOST, G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_CONNECT_RETRIES,
      g_param_spec_uint ("connect-retries", "Connect retries",
          "Extra connect attempts, one per second", 0, G_MAXUINT,
          GMTP_DEFAULT_CONNECT_RETRIES,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_CLOSED,
      g_param_spec_boolean ("close-socket", "Close socket",
          "Close the socket when the element stops", GMTP_DEFAULT_CLOSED,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_CAPS,
      g_param_spec_boxed ("caps", "Caps",
          "Caps of the received stream (pushed as a CAPS event)",
          GST_TYPE_CAPS, G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_IDLE_TIMEOUT,
      g_param_spec_uint ("idle-timeout", "Idle timeout",
          "Send EOS after this many seconds without data once data has "
          "arrived (0 = never)", 0, G_MAXUINT, GMTP_DEFAULT_IDLE_TIMEOUT,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_BYTES_RECEIVED,
      g_param_spec_uint64 ("bytes-received", "Bytes received",
          "Payload bytes received", 0, G_MAXUINT64, 0,
          G_PARAM_READABLE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_PACKETS_RECEIVED,
      g_param_spec_uint64 ("packets-received", "Datagrams received",
          "GMTP datagrams received", 0, G_MAXUINT64, 0,
          G_PARAM_READABLE | G_PARAM_STATIC_STRINGS));

  signals[SIGNAL_CONNECTED] = g_signal_new ("connected",
      G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_FIRST, 0, NULL, NULL, NULL,
      G_TYPE_NONE, 1, G_TYPE_INT);

  gst_element_class_add_static_pad_template (element_class, &srctemplate);
  gst_element_class_set_static_metadata (element_class, "GMTP client source",
      "Source/Network", "Receive data as a client over GMTP (kernel or GMTP-over-UDP)",
      "Leandro Melo de Sales <leandroal@gmail.com>");

  bs->get_caps = gst_gmtp_client_src_getcaps;
  bs->start = gst_gmtp_client_src_start;
  bs->stop = gst_gmtp_client_src_stop;
  bs->unlock = gst_gmtp_client_src_unlock;
  bs->unlock_stop = gst_gmtp_client_src_unlock_stop;
  ps->create = gst_gmtp_client_src_create;

  GST_DEBUG_CATEGORY_INIT (gmtpclientsrc_debug, "gmtpclientsrc", 0, "GMTP client source");
}
