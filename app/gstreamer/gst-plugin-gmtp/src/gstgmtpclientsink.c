/* SPDX-License-Identifier: AGPL-3.0-only */
/*
 * gmtpclientsink: send a pipeline to a GMTP server (gmtpserversrc).
 *
 * Copyright (C) 2007-2026 Leandro Melo de Sales <leandroal@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License version 3 as
 * published by the Free Software Foundation. See COPYING.AGPL-3.0 at the
 * root of the repository.
 */

/**
 * SECTION:element-gmtpclientsink
 *
 * Connects to a GMTP server and sends each buffer split into datagrams of
 * at most chunk-size bytes (never above 1400 or the socket MSS).
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <errno.h>
#include "gstgmtpclientsink.h"

GST_DEBUG_CATEGORY_STATIC (gmtpclientsink_debug);
#define GST_CAT_DEFAULT gmtpclientsink_debug

enum
{
  PROP_PORT = GMTP_PROP_LAST_COMMON,
  PROP_HOST,
  PROP_CLOSED,
  PROP_CHUNK_SIZE,
  PROP_CONNECT_RETRIES,
  PROP_BYTES_SENT,
  PROP_PACKETS_SENT
};

enum
{
  SIGNAL_CONNECTED,
  LAST_SIGNAL
};
static guint signals[LAST_SIGNAL];

static GstStaticPadTemplate sinktemplate = GST_STATIC_PAD_TEMPLATE ("sink",
    GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);

G_DEFINE_TYPE (GstGMTPClientSink, gst_gmtp_client_sink, GST_TYPE_BASE_SINK);

static gboolean
gst_gmtp_client_sink_start (GstBaseSink * bsink)
{
  GstGMTPClientSink *sink = GST_GMTP_CLIENT_SINK (bsink);

  g_atomic_int_set (&sink->unlock, 0);
  sink->bytes_sent = sink->packets_sent = 0;
  sink->conn = gst_gmtp_conn_connect (GST_ELEMENT (sink), sink->host,
      sink->port, sink->connect_retries, &sink->unlock, &sink->opts);
  if (!sink->conn)
    return FALSE;
  sink->mss = gst_gmtp_conn_mss (GST_ELEMENT (sink), sink->conn);
  g_signal_emit (sink, signals[SIGNAL_CONNECTED], 0,
      gst_gmtp_conn_native_fd (sink->conn));
  return TRUE;
}

static gboolean
gst_gmtp_client_sink_stop (GstBaseSink * bsink)
{
  GstGMTPClientSink *sink = GST_GMTP_CLIENT_SINK (bsink);

  GST_INFO_OBJECT (sink, "stopping: %" G_GUINT64_FORMAT " datagrams, %"
      G_GUINT64_FORMAT " bytes sent", sink->packets_sent, sink->bytes_sent);
  if (sink->closed)
    gst_gmtp_conn_close (GST_ELEMENT (sink), &sink->conn);
  return TRUE;
}

static gboolean
gst_gmtp_client_sink_unlock (GstBaseSink * bsink)
{
  g_atomic_int_set (&GST_GMTP_CLIENT_SINK (bsink)->unlock, 1);
  return TRUE;
}

static gboolean
gst_gmtp_client_sink_unlock_stop (GstBaseSink * bsink)
{
  g_atomic_int_set (&GST_GMTP_CLIENT_SINK (bsink)->unlock, 0);
  return TRUE;
}

static GstFlowReturn
gst_gmtp_client_sink_render (GstBaseSink * bsink, GstBuffer * buf)
{
  GstGMTPClientSink *sink = GST_GMTP_CLIENT_SINK (bsink);
  GstMapInfo map;
  gssize pkts;

  if (!gst_buffer_map (buf, &map, GST_MAP_READ)) {
    GST_ELEMENT_ERROR (sink, RESOURCE, READ, (NULL), ("Could not map buffer"));
    return GST_FLOW_ERROR;
  }
  pkts = gst_gmtp_conn_send_chunks (GST_ELEMENT (sink), sink->conn, map.data,
      map.size, MIN (sink->chunk_size, sink->mss), &sink->bytes_sent);
  gst_buffer_unmap (buf, &map);
  if (pkts < 0) {
    GST_ELEMENT_ERROR (sink, RESOURCE, WRITE, (NULL),
        ("GMTP send failed: %s", gst_gmtp_conn_errstr (sink->conn)));
    return GST_FLOW_ERROR;
  }
  sink->packets_sent += pkts;
  return GST_FLOW_OK;
}

static void
gst_gmtp_client_sink_set_property (GObject * object, guint prop_id,
    const GValue * value, GParamSpec * pspec)
{
  GstGMTPClientSink *sink = GST_GMTP_CLIENT_SINK (object);

  if (gst_gmtp_sockopts_set_property (&sink->opts, prop_id, value))
    return;
  switch (prop_id) {
    case PROP_PORT:
      sink->port = g_value_get_int (value);
      break;
    case PROP_HOST:
      g_free (sink->host);
      sink->host = g_value_dup_string (value);
      if (!sink->host)
        sink->host = g_strdup (GMTP_DEFAULT_HOST);
      break;
    case PROP_CLOSED:
      sink->closed = g_value_get_boolean (value);
      break;
    case PROP_CHUNK_SIZE:
      sink->chunk_size = g_value_get_uint (value);
      break;
    case PROP_CONNECT_RETRIES:
      sink->connect_retries = g_value_get_uint (value);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
  }
}

static void
gst_gmtp_client_sink_get_property (GObject * object, guint prop_id,
    GValue * value, GParamSpec * pspec)
{
  GstGMTPClientSink *sink = GST_GMTP_CLIENT_SINK (object);

  if (gst_gmtp_sockopts_get_property (&sink->opts, prop_id, value))
    return;
  switch (prop_id) {
    case PROP_PORT:
      g_value_set_int (value, sink->port);
      break;
    case PROP_HOST:
      g_value_set_string (value, sink->host);
      break;
    case PROP_CLOSED:
      g_value_set_boolean (value, sink->closed);
      break;
    case PROP_CHUNK_SIZE:
      g_value_set_uint (value, sink->chunk_size);
      break;
    case PROP_CONNECT_RETRIES:
      g_value_set_uint (value, sink->connect_retries);
      break;
    case PROP_BYTES_SENT:
      g_value_set_uint64 (value, sink->bytes_sent);
      break;
    case PROP_PACKETS_SENT:
      g_value_set_uint64 (value, sink->packets_sent);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
  }
}

static void
gst_gmtp_client_sink_finalize (GObject * object)
{
  GstGMTPClientSink *sink = GST_GMTP_CLIENT_SINK (object);

  g_free (sink->host);
  gst_gmtp_sockopts_clear (&sink->opts);
  G_OBJECT_CLASS (gst_gmtp_client_sink_parent_class)->finalize (object);
}

static void
gst_gmtp_client_sink_init (GstGMTPClientSink * sink)
{
  sink->port = GMTP_DEFAULT_PORT;
  sink->host = g_strdup (GMTP_DEFAULT_HOST);
  sink->conn = NULL;
  sink->closed = GMTP_DEFAULT_CLOSED;
  sink->chunk_size = GMTP_DEFAULT_CHUNK_SIZE;
  sink->connect_retries = GMTP_DEFAULT_CONNECT_RETRIES;
  sink->mss = GMTP_MAX_CHUNK_SIZE;
  gst_gmtp_sockopts_init (&sink->opts);
  gst_base_sink_set_sync (GST_BASE_SINK (sink), FALSE);
  gst_base_sink_set_async_enabled (GST_BASE_SINK (sink), FALSE);
}

static void
gst_gmtp_client_sink_class_init (GstGMTPClientSinkClass * klass)
{
  GObjectClass *gobject_class = G_OBJECT_CLASS (klass);
  GstElementClass *element_class = GST_ELEMENT_CLASS (klass);
  GstBaseSinkClass *bs = GST_BASE_SINK_CLASS (klass);

  gobject_class->set_property = gst_gmtp_client_sink_set_property;
  gobject_class->get_property = gst_gmtp_client_sink_get_property;
  gobject_class->finalize = gst_gmtp_client_sink_finalize;

  gst_gmtp_install_sockopt_properties (gobject_class);
  g_object_class_install_property (gobject_class, PROP_PORT,
      g_param_spec_int ("port", "Port", "Port of the GMTP server", 0, 65535,
          GMTP_DEFAULT_PORT, G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_HOST,
      g_param_spec_string ("host", "Host", "GMTP server host or IPv4 address",
          GMTP_DEFAULT_HOST, G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_CLOSED,
      g_param_spec_boolean ("close-socket", "Close",
          "Close the socket when the element stops", GMTP_DEFAULT_CLOSED,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_CHUNK_SIZE,
      g_param_spec_uint ("chunk-size", "Chunk size",
          "Maximum payload per GMTP datagram (capped at 1400 and the MSS)",
          188, GMTP_MAX_CHUNK_SIZE, GMTP_DEFAULT_CHUNK_SIZE,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_CONNECT_RETRIES,
      g_param_spec_uint ("connect-retries", "Connect retries",
          "Extra connect attempts, one per second", 0, G_MAXUINT,
          GMTP_DEFAULT_CONNECT_RETRIES,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_BYTES_SENT,
      g_param_spec_uint64 ("bytes-sent", "Bytes sent", "Payload bytes sent",
          0, G_MAXUINT64, 0, G_PARAM_READABLE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_PACKETS_SENT,
      g_param_spec_uint64 ("packets-sent", "Datagrams sent",
          "GMTP datagrams sent", 0, G_MAXUINT64, 0,
          G_PARAM_READABLE | G_PARAM_STATIC_STRINGS));

  signals[SIGNAL_CONNECTED] = g_signal_new ("connected",
      G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_FIRST, 0, NULL, NULL, NULL,
      G_TYPE_NONE, 1, G_TYPE_INT);

  gst_element_class_add_static_pad_template (element_class, &sinktemplate);
  gst_element_class_set_static_metadata (element_class, "GMTP client sink",
      "Sink/Network", "Send data as a client over GMTP",
      "Leandro Melo de Sales <leandroal@gmail.com>");

  bs->start = gst_gmtp_client_sink_start;
  bs->stop = gst_gmtp_client_sink_stop;
  bs->render = gst_gmtp_client_sink_render;
  bs->unlock = gst_gmtp_client_sink_unlock;
  bs->unlock_stop = gst_gmtp_client_sink_unlock_stop;

  GST_DEBUG_CATEGORY_INIT (gmtpclientsink_debug, "gmtpclientsink", 0,
      "GMTP client sink");
}
