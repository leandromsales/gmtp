/* SPDX-License-Identifier: AGPL-3.0-only */
/*
 * gmtpserversink: serve a pipeline to GMTP clients.
 *
 * Copyright (C) 2007-2026 Leandro Melo de Sales <leandroal@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License version 3 as
 * published by the Free Software Foundation. See COPYING.AGPL-3.0 at the
 * root of the repository.
 */

/**
 * SECTION:element-gmtpserversink
 *
 * Listens on a GMTP socket (Linux kernel SOCK_GMTP or portable libgmtp
 * over UDP, selected by the transport property) and sends every buffer
 * to each accepted client, split into datagrams of at most chunk-size
 * bytes (default 1316 = 7 MPEG-TS packets; never above 1400 or the
 * socket MSS). Sends happen on the streaming thread with the buffer
 * mapped for the duration of the call, so no buffer outlives render().
 * A client whose send fails is closed and dropped; the stream goes on.
 *
 * |[
 * gst-launch-1.0 videotestsrc is-live=true ! x264enc tune=zerolatency !
 *     mpegtsmux ! gmtpserversink port=5001 flowname=1234567812345678
 * ]|
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <errno.h>
#include "gstgmtpserversink.h"

GST_DEBUG_CATEGORY_STATIC (gmtpserversink_debug);
#define GST_CAT_DEFAULT gmtpserversink_debug

enum
{
  PROP_PORT = GMTP_PROP_LAST_COMMON,
  PROP_CLOSED,
  PROP_WAIT_CONNECTIONS,
  PROP_CHUNK_SIZE,
  PROP_MIN_CLIENTS,
  PROP_BYTES_SENT,
  PROP_PACKETS_SENT,
  PROP_NUM_CLIENTS
};

enum
{
  SIGNAL_CONNECTED,
  LAST_SIGNAL
};
static guint signals[LAST_SIGNAL];

static GstStaticPadTemplate sinktemplate = GST_STATIC_PAD_TEMPLATE ("sink",
    GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);

G_DEFINE_TYPE (GstGMTPServerSink, gst_gmtp_server_sink, GST_TYPE_BASE_SINK);

static void
client_free (GstGMTPClient * c)
{
  gst_gmtp_conn_close (NULL, &c->conn);
  g_free (c);
}

static void
add_client (GstGMTPServerSink * sink, GstGMTPConn * conn)
{
  GstGMTPClient *c = g_new0 (GstGMTPClient, 1);
  guint n;
  int fd;

  c->conn = conn;
  c->mss = gst_gmtp_conn_mss (GST_ELEMENT (sink), conn);
  fd = gst_gmtp_conn_native_fd (conn);
  g_mutex_lock (&sink->lock);
  sink->clients = g_list_append (sink->clients, c);
  n = g_list_length (sink->clients);
  g_cond_broadcast (&sink->cond);
  g_mutex_unlock (&sink->lock);
  GST_INFO_OBJECT (sink, "client joined (fd %d, MSS %u), %u client(s)", fd,
      c->mss, n);
  g_signal_emit (sink, signals[SIGNAL_CONNECTED], 0, fd);
}

static gpointer
accept_loop (gpointer data)
{
  GstGMTPServerSink *sink = data;

  while (!g_atomic_int_get (&sink->stopping)) {
    GstGMTPConn *c = gst_gmtp_conn_accept (GST_ELEMENT (sink), sink->conn, 200);
    if (c)
      add_client (sink, c);
  }
  return NULL;
}

static gboolean
gst_gmtp_server_sink_start (GstBaseSink * bsink)
{
  GstGMTPServerSink *sink = GST_GMTP_SERVER_SINK (bsink);

  sink->bytes_sent = sink->packets_sent = sink->buffers = 0;
  g_atomic_int_set (&sink->stopping, 0);
  g_atomic_int_set (&sink->unlock, 0);
  sink->conn = gst_gmtp_conn_listen (GST_ELEMENT (sink), sink->port,
      &sink->opts);
  if (!sink->conn)
    return FALSE;

  /* A live source must not lose its first frames before anyone listens:
   * accept min-clients receivers before the pipeline starts streaming. */
  while (g_list_length (sink->clients) < sink->min_clients) {
    GstGMTPConn *c = gst_gmtp_conn_accept (GST_ELEMENT (sink), sink->conn, 200);
    if (g_atomic_int_get (&sink->unlock)) {
      if (c)
        gst_gmtp_conn_close (GST_ELEMENT (sink), &c);
      break;
    }
    if (c)
      add_client (sink, c);
  }

  if (sink->wait_connections)
    sink->accept_thread = g_thread_new ("gmtp-accept", accept_loop, sink);
  return TRUE;
}

static gboolean
gst_gmtp_server_sink_stop (GstBaseSink * bsink)
{
  GstGMTPServerSink *sink = GST_GMTP_SERVER_SINK (bsink);

  g_atomic_int_set (&sink->stopping, 1);
  if (sink->accept_thread) {
    g_thread_join (sink->accept_thread);
    sink->accept_thread = NULL;
  }
  GST_INFO_OBJECT (sink, "stopping: %" G_GUINT64_FORMAT " buffers, %"
      G_GUINT64_FORMAT " datagrams, %" G_GUINT64_FORMAT " bytes sent",
      sink->buffers, sink->packets_sent, sink->bytes_sent);
  g_mutex_lock (&sink->lock);
  if (sink->closed) {
    g_list_free_full (sink->clients, (GDestroyNotify) client_free);
    sink->clients = NULL;
  }
  g_mutex_unlock (&sink->lock);
  gst_gmtp_conn_close (GST_ELEMENT (sink), &sink->conn);
  return TRUE;
}

static gboolean
gst_gmtp_server_sink_unlock (GstBaseSink * bsink)
{
  g_atomic_int_set (&GST_GMTP_SERVER_SINK (bsink)->unlock, 1);
  return TRUE;
}

static gboolean
gst_gmtp_server_sink_unlock_stop (GstBaseSink * bsink)
{
  g_atomic_int_set (&GST_GMTP_SERVER_SINK (bsink)->unlock, 0);
  return TRUE;
}

static GstFlowReturn
gst_gmtp_server_sink_render (GstBaseSink * bsink, GstBuffer * buf)
{
  GstGMTPServerSink *sink = GST_GMTP_SERVER_SINK (bsink);
  GstMapInfo map;
  GList *l, *next;

  if (!gst_buffer_map (buf, &map, GST_MAP_READ)) {
    GST_ELEMENT_ERROR (sink, RESOURCE, READ, (NULL), ("Could not map buffer"));
    return GST_FLOW_ERROR;
  }

  g_mutex_lock (&sink->lock);
  sink->buffers++;
  for (l = sink->clients; l != NULL; l = next) {
    GstGMTPClient *c = l->data;
    guint64 bytes = 0;
    gssize pkts;

    next = l->next;
    pkts = gst_gmtp_conn_send_chunks (GST_ELEMENT (sink), c->conn, map.data,
        map.size, MIN (sink->chunk_size, c->mss), &bytes);
    c->bytes += bytes;
    sink->bytes_sent += bytes;
    if (pkts < 0) {
      GST_WARNING_OBJECT (sink, "send to a client failed (%s), dropping "
          "it after %" G_GUINT64_FORMAT " bytes",
          gst_gmtp_conn_errstr (c->conn), c->bytes);
      sink->clients = g_list_delete_link (sink->clients, l);
      client_free (c);
      continue;
    }
    c->packets += pkts;
    sink->packets_sent += pkts;
  }
  g_mutex_unlock (&sink->lock);

  gst_buffer_unmap (buf, &map);
  return GST_FLOW_OK;
}

static void
gst_gmtp_server_sink_set_property (GObject * object, guint prop_id,
    const GValue * value, GParamSpec * pspec)
{
  GstGMTPServerSink *sink = GST_GMTP_SERVER_SINK (object);

  if (gst_gmtp_sockopts_set_property (&sink->opts, prop_id, value))
    return;
  switch (prop_id) {
    case PROP_PORT:
      sink->port = g_value_get_int (value);
      break;
    case PROP_CLOSED:
      sink->closed = g_value_get_boolean (value);
      break;
    case PROP_WAIT_CONNECTIONS:
      sink->wait_connections = g_value_get_boolean (value);
      break;
    case PROP_CHUNK_SIZE:
      sink->chunk_size = g_value_get_uint (value);
      break;
    case PROP_MIN_CLIENTS:
      sink->min_clients = g_value_get_uint (value);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
  }
}

static void
gst_gmtp_server_sink_get_property (GObject * object, guint prop_id,
    GValue * value, GParamSpec * pspec)
{
  GstGMTPServerSink *sink = GST_GMTP_SERVER_SINK (object);

  if (gst_gmtp_sockopts_get_property (&sink->opts, prop_id, value))
    return;
  switch (prop_id) {
    case PROP_PORT:
      g_value_set_int (value, sink->port);
      break;
    case PROP_CLOSED:
      g_value_set_boolean (value, sink->closed);
      break;
    case PROP_WAIT_CONNECTIONS:
      g_value_set_boolean (value, sink->wait_connections);
      break;
    case PROP_CHUNK_SIZE:
      g_value_set_uint (value, sink->chunk_size);
      break;
    case PROP_MIN_CLIENTS:
      g_value_set_uint (value, sink->min_clients);
      break;
    case PROP_BYTES_SENT:
      g_mutex_lock (&sink->lock);
      g_value_set_uint64 (value, sink->bytes_sent);
      g_mutex_unlock (&sink->lock);
      break;
    case PROP_PACKETS_SENT:
      g_mutex_lock (&sink->lock);
      g_value_set_uint64 (value, sink->packets_sent);
      g_mutex_unlock (&sink->lock);
      break;
    case PROP_NUM_CLIENTS:
      g_mutex_lock (&sink->lock);
      g_value_set_uint (value, g_list_length (sink->clients));
      g_mutex_unlock (&sink->lock);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
  }
}

static void
gst_gmtp_server_sink_finalize (GObject * object)
{
  GstGMTPServerSink *sink = GST_GMTP_SERVER_SINK (object);

  g_list_free_full (sink->clients, (GDestroyNotify) client_free);
  gst_gmtp_sockopts_clear (&sink->opts);
  g_mutex_clear (&sink->lock);
  g_cond_clear (&sink->cond);
  G_OBJECT_CLASS (gst_gmtp_server_sink_parent_class)->finalize (object);
}

static void
gst_gmtp_server_sink_init (GstGMTPServerSink * sink)
{
  sink->port = GMTP_DEFAULT_PORT;
  sink->conn = NULL;
  sink->closed = GMTP_DEFAULT_CLOSED;
  sink->wait_connections = GMTP_DEFAULT_WAIT_CONNECTIONS;
  sink->chunk_size = GMTP_DEFAULT_CHUNK_SIZE;
  sink->min_clients = GMTP_DEFAULT_MIN_CLIENTS;
  gst_gmtp_sockopts_init (&sink->opts);
  g_mutex_init (&sink->lock);
  g_cond_init (&sink->cond);
  /* Live network sink: do not drop late buffers, do not wait on the clock
   * beyond what upstream (e.g. a live source) already paces. */
  gst_base_sink_set_sync (GST_BASE_SINK (sink), FALSE);
  /* A live network sink must not wait for a preroll buffer, or a live
   * upstream (videotestsrc, appsrc is-live, etc.) deadlocks in PAUSED. */
  gst_base_sink_set_async_enabled (GST_BASE_SINK (sink), FALSE);
}

static void
gst_gmtp_server_sink_class_init (GstGMTPServerSinkClass * klass)
{
  GObjectClass *gobject_class = G_OBJECT_CLASS (klass);
  GstElementClass *element_class = GST_ELEMENT_CLASS (klass);
  GstBaseSinkClass *bs = GST_BASE_SINK_CLASS (klass);

  gobject_class->set_property = gst_gmtp_server_sink_set_property;
  gobject_class->get_property = gst_gmtp_server_sink_get_property;
  gobject_class->finalize = gst_gmtp_server_sink_finalize;

  gst_gmtp_install_sockopt_properties (gobject_class);
  g_object_class_install_property (gobject_class, PROP_PORT,
      g_param_spec_int ("port", "Port", "Port to listen on", 0, 65535,
          GMTP_DEFAULT_PORT, G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_CLOSED,
      g_param_spec_boolean ("close-socket", "Close",
          "Close the client sockets when the element stops",
          GMTP_DEFAULT_CLOSED, G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_WAIT_CONNECTIONS,
      g_param_spec_boolean ("wait-connections", "Wait connections",
          "Keep accepting new clients while streaming",
          GMTP_DEFAULT_WAIT_CONNECTIONS,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_CHUNK_SIZE,
      g_param_spec_uint ("chunk-size", "Chunk size",
          "Maximum payload per GMTP datagram (capped at 1400 and the MSS)",
          188, GMTP_MAX_CHUNK_SIZE, GMTP_DEFAULT_CHUNK_SIZE,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_MIN_CLIENTS,
      g_param_spec_uint ("min-clients", "Minimum clients",
          "Clients to accept before streaming starts (0 = start at once)",
          0, 1024, GMTP_DEFAULT_MIN_CLIENTS,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_BYTES_SENT,
      g_param_spec_uint64 ("bytes-sent", "Bytes sent",
          "Payload bytes sent to all clients", 0, G_MAXUINT64, 0,
          G_PARAM_READABLE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_PACKETS_SENT,
      g_param_spec_uint64 ("packets-sent", "Datagrams sent",
          "GMTP datagrams sent to all clients", 0, G_MAXUINT64, 0,
          G_PARAM_READABLE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (gobject_class, PROP_NUM_CLIENTS,
      g_param_spec_uint ("num-clients", "Clients", "Connected clients", 0,
          G_MAXUINT, 0, G_PARAM_READABLE | G_PARAM_STATIC_STRINGS));

  signals[SIGNAL_CONNECTED] = g_signal_new ("connected",
      G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_FIRST, 0, NULL, NULL, NULL,
      G_TYPE_NONE, 1, G_TYPE_INT);

  gst_element_class_add_static_pad_template (element_class, &sinktemplate);
  gst_element_class_set_static_metadata (element_class, "GMTP server sink",
      "Sink/Network", "Send data as a GMTP server to many clients (kernel or GMTP-over-UDP)",
      "Leandro Melo de Sales <leandroal@gmail.com>");

  bs->start = gst_gmtp_server_sink_start;
  bs->stop = gst_gmtp_server_sink_stop;
  bs->render = gst_gmtp_server_sink_render;
  bs->unlock = gst_gmtp_server_sink_unlock;
  bs->unlock_stop = gst_gmtp_server_sink_unlock_stop;

  GST_DEBUG_CATEGORY_INIT (gmtpserversink_debug, "gmtpserversink", 0,
      "GMTP server sink");
}
