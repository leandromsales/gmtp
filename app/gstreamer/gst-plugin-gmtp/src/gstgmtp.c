/* SPDX-License-Identifier: AGPL-3.0-only */
/*
 * gst-plugin-gmtp: shared helpers and transport dispatch (kernel or
 * libgmtp) for the GMTP elements.
 *
 * Copyright (C) 2007-2026 Leandro Melo de Sales <leandroal@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License version 3 as
 * published by the Free Software Foundation. See COPYING.AGPL-3.0 at the
 * root of the repository.
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "gstgmtp_backend.h"

#include <errno.h>
#include <string.h>

#define GST_CAT_DEFAULT gmtp_debug

static const GEnumValue transport_values[] = {
  {GST_GMTP_TRANSPORT_AUTO, "Automatic (kernel on Linux when available, else UDP)",
        "auto"},
  {GST_GMTP_TRANSPORT_KERNEL, "Linux kernel SOCK_GMTP sockets", "kernel"},
  {GST_GMTP_TRANSPORT_UDP, "Portable libgmtp (GMTP-over-UDP)", "udp"},
  {0, NULL, NULL}
};

GType
gst_gmtp_transport_get_type (void)
{
  static gsize type = 0;

  if (g_once_init_enter (&type)) {
    GType t = g_enum_register_static ("GstGMTPTransport", transport_values);
    g_once_init_leave (&type, t);
  }
  return type;
}

GstGMTPConn *
gst_gmtp_conn_alloc (GstGMTPTransport kind)
{
  GstGMTPConn *c = g_new0 (GstGMTPConn, 1);

  c->kind = kind;
#ifdef HAVE_GMTP_KERNEL
  c->fd = -1;
#endif
  return c;
}

static GstGMTPTransport
resolve_transport (GstElement * element, const GstGMTPSockOpts * o)
{
  GstGMTPTransport want = o ? o->transport : GST_GMTP_TRANSPORT_AUTO;

  if (want == GST_GMTP_TRANSPORT_KERNEL) {
#ifndef HAVE_GMTP_KERNEL
    GST_ELEMENT_ERROR (element, RESOURCE, OPEN_READ_WRITE, (NULL),
        ("transport=kernel was requested, but this build of gst-plugin-gmtp "
            "does not include the Linux kernel backend."));
    return (GstGMTPTransport) - 1;
#else
    return GST_GMTP_TRANSPORT_KERNEL;
#endif
  }
  if (want == GST_GMTP_TRANSPORT_UDP) {
#ifndef HAVE_LIBGMTP
    GST_ELEMENT_ERROR (element, RESOURCE, OPEN_READ_WRITE, (NULL),
        ("transport=udp was requested, but this build of gst-plugin-gmtp "
            "does not include the libgmtp backend."));
    return (GstGMTPTransport) - 1;
#else
    return GST_GMTP_TRANSPORT_UDP;
#endif
  }

  /* auto: a configured relay is a libgmtp concept, so prefer UDP. */
  if (o && o->relay && o->relay[0] != '\0') {
#ifdef HAVE_LIBGMTP
    return GST_GMTP_TRANSPORT_UDP;
#else
    GST_ELEMENT_ERROR (element, RESOURCE, OPEN_READ_WRITE, (NULL),
        ("the relay property is set, but this build has no libgmtp backend."));
    return (GstGMTPTransport) - 1;
#endif
  }
#ifdef HAVE_GMTP_KERNEL
  if (gst_gmtp_kernel_probe ())
    return GST_GMTP_TRANSPORT_KERNEL;
#endif
#ifdef HAVE_LIBGMTP
  return GST_GMTP_TRANSPORT_UDP;
#endif
  GST_ELEMENT_ERROR (element, RESOURCE, OPEN_READ_WRITE, (NULL),
      ("no GMTP transport is available in this build of gst-plugin-gmtp."));
  return (GstGMTPTransport) - 1;
}

GstGMTPConn *
gst_gmtp_conn_listen (GstElement * element, int port,
    const GstGMTPSockOpts * o)
{
  GstGMTPTransport t = resolve_transport (element, o);

  if ((int) t < 0)
    return NULL;
#ifdef HAVE_GMTP_KERNEL
  if (t == GST_GMTP_TRANSPORT_KERNEL)
    return gst_gmtp_kernel_listen (element, port, o);
#endif
#ifdef HAVE_LIBGMTP
  if (t == GST_GMTP_TRANSPORT_UDP)
    return gst_gmtp_udp_listen (element, port, o);
#endif
  return NULL;
}

GstGMTPConn *
gst_gmtp_conn_accept (GstElement * element, GstGMTPConn * listen,
    gint timeout_ms)
{
  if (!listen)
    return NULL;
#ifdef HAVE_GMTP_KERNEL
  if (listen->kind == GST_GMTP_TRANSPORT_KERNEL)
    return gst_gmtp_kernel_accept (element, listen, timeout_ms);
#endif
#ifdef HAVE_LIBGMTP
  if (listen->kind == GST_GMTP_TRANSPORT_UDP)
    return gst_gmtp_udp_accept (element, listen, timeout_ms);
#endif
  return NULL;
}

GstGMTPConn *
gst_gmtp_conn_connect (GstElement * element, const gchar * host, int port,
    guint retries, volatile gint * unlock, const GstGMTPSockOpts * o)
{
  GstGMTPTransport t = resolve_transport (element, o);

  if ((int) t < 0)
    return NULL;
#ifdef HAVE_GMTP_KERNEL
  if (t == GST_GMTP_TRANSPORT_KERNEL)
    return gst_gmtp_kernel_connect (element, host, port, retries, unlock, o);
#endif
#ifdef HAVE_LIBGMTP
  if (t == GST_GMTP_TRANSPORT_UDP)
    return gst_gmtp_udp_connect (element, host, port, retries, unlock, o);
#endif
  return NULL;
}

void
gst_gmtp_conn_close (GstElement * element, GstGMTPConn ** conn)
{
  GstGMTPConn *c;

  if (!conn || !*conn)
    return;
  c = *conn;
#ifdef HAVE_GMTP_KERNEL
  if (c->kind == GST_GMTP_TRANSPORT_KERNEL)
    gst_gmtp_kernel_close (element, c);
#endif
#ifdef HAVE_LIBGMTP
  if (c->kind == GST_GMTP_TRANSPORT_UDP)
    gst_gmtp_udp_close (element, c);
#endif
  g_free (c);
  *conn = NULL;
}

guint
gst_gmtp_conn_mss (GstElement * element, GstGMTPConn * conn)
{
  if (!conn)
    return GMTP_MAX_CHUNK_SIZE;
#ifdef HAVE_GMTP_KERNEL
  if (conn->kind == GST_GMTP_TRANSPORT_KERNEL)
    return gst_gmtp_kernel_mss (element, conn);
#endif
#ifdef HAVE_LIBGMTP
  if (conn->kind == GST_GMTP_TRANSPORT_UDP)
    return gst_gmtp_udp_mss (element, conn);
#endif
  return GMTP_MAX_CHUNK_SIZE;
}

int
gst_gmtp_conn_native_fd (const GstGMTPConn * conn)
{
#ifdef HAVE_GMTP_KERNEL
  if (conn && conn->kind == GST_GMTP_TRANSPORT_KERNEL)
    return conn->fd;
#endif
  (void) conn;
  return -1;
}

GstGMTPTransport
gst_gmtp_conn_transport (const GstGMTPConn * conn)
{
  return conn ? conn->kind : GST_GMTP_TRANSPORT_AUTO;
}

const gchar *
gst_gmtp_conn_errstr (const GstGMTPConn * conn)
{
#ifdef HAVE_LIBGMTP
  if (conn && conn->kind == GST_GMTP_TRANSPORT_UDP)
    return gmtp_lib_strerror (conn->last_err);
#endif
  (void) conn;
  return g_strerror (errno);
}

GstFlowReturn
gst_gmtp_conn_read_buffer (GstElement * element, GstGMTPConn * conn,
    guint idle_timeout_s, gboolean have_data, volatile gint * unlock,
    GstBuffer ** buf)
{
  if (!conn) {
    GST_ELEMENT_ERROR (element, RESOURCE, READ, (NULL),
        ("GMTP connection is not open"));
    return GST_FLOW_ERROR;
  }
#ifdef HAVE_GMTP_KERNEL
  if (conn->kind == GST_GMTP_TRANSPORT_KERNEL)
    return gst_gmtp_kernel_read_buffer (element, conn, idle_timeout_s,
        have_data, unlock, buf);
#endif
#ifdef HAVE_LIBGMTP
  if (conn->kind == GST_GMTP_TRANSPORT_UDP)
    return gst_gmtp_udp_read_buffer (element, conn, idle_timeout_s, have_data,
        unlock, buf);
#endif
  return GST_FLOW_ERROR;
}

gssize
gst_gmtp_conn_send_chunks (GstElement * element, GstGMTPConn * conn,
    const guint8 * data, gsize size, guint chunk, guint64 * bytes_out)
{
  if (!conn)
    return -1;
#ifdef HAVE_GMTP_KERNEL
  if (conn->kind == GST_GMTP_TRANSPORT_KERNEL)
    return gst_gmtp_kernel_send_chunks (element, conn, data, size, chunk,
        bytes_out);
#endif
#ifdef HAVE_LIBGMTP
  if (conn->kind == GST_GMTP_TRANSPORT_UDP)
    return gst_gmtp_udp_send_chunks (element, conn, data, size, chunk,
        bytes_out);
#endif
  return -1;
}

void
gst_gmtp_sockopts_clear (GstGMTPSockOpts * o)
{
  g_clear_pointer (&o->flowname, g_free);
  g_clear_pointer (&o->relay, g_free);
}

void
gst_gmtp_sockopts_init (GstGMTPSockOpts * o)
{
  o->flowname = g_strdup (GMTP_DEFAULT_FLOWNAME);
  o->max_tx_rate = GMTP_DEFAULT_MAX_TX_RATE;
  o->media_rate = GMTP_DEFAULT_MEDIA_RATE;
  o->transport = GST_GMTP_TRANSPORT_AUTO;
  o->relay = g_strdup ("");
}

void
gst_gmtp_install_sockopt_properties (GObjectClass * klass)
{
  g_object_class_install_property (klass, GMTP_PROP_FLOWNAME,
      g_param_spec_string ("flowname", "Flow name",
          "GMTP flow name (up to 16 bytes, zero padded). Server and clients "
          "of one stream must use the same value", GMTP_DEFAULT_FLOWNAME,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (klass, GMTP_PROP_MAX_TX_RATE,
      g_param_spec_uint ("max-tx-rate", "Max TX rate",
          "Maximum transmit rate in bytes/s (0 = backend default, unlimited)",
          0, G_MAXINT, GMTP_DEFAULT_MAX_TX_RATE,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (klass, GMTP_PROP_MEDIA_RATE,
      g_param_spec_uint ("media-rate", "Media rate",
          "Media rate in bytes/s on the wire (0 = backend default)",
          0, G_MAXINT, GMTP_DEFAULT_MEDIA_RATE,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (klass, GMTP_PROP_TRANSPORT,
      g_param_spec_enum ("transport", "Transport",
          "Socket backend: auto (kernel on Linux when available, else "
          "GMTP-over-UDP), kernel, or udp", GST_TYPE_GMTP_TRANSPORT,
          GST_GMTP_TRANSPORT_AUTO, G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (klass, GMTP_PROP_RELAY,
      g_param_spec_string ("relay", "Relay",
          "GMTP-over-UDP relay endpoint as host:port or [IPv6]:port. When "
          "set, clients connect through this relay and transport=auto "
          "selects the libgmtp backend. Empty disables it", "",
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
}

gboolean
gst_gmtp_sockopts_set_property (GstGMTPSockOpts * o, guint prop_id,
    const GValue * value)
{
  switch (prop_id) {
    case GMTP_PROP_FLOWNAME:{
      const gchar *s = g_value_get_string (value);
      g_free (o->flowname);
      o->flowname = g_strdup (s ? s : "");
      if (strlen (o->flowname) > GMTP_FLOWNAME_LEN)
        o->flowname[GMTP_FLOWNAME_LEN] = '\0';
      return TRUE;
    }
    case GMTP_PROP_MAX_TX_RATE:
      o->max_tx_rate = g_value_get_uint (value);
      return TRUE;
    case GMTP_PROP_MEDIA_RATE:
      o->media_rate = g_value_get_uint (value);
      return TRUE;
    case GMTP_PROP_TRANSPORT:
      o->transport = g_value_get_enum (value);
      return TRUE;
    case GMTP_PROP_RELAY:{
      const gchar *s = g_value_get_string (value);
      g_free (o->relay);
      o->relay = g_strdup (s ? s : "");
      return TRUE;
    }
    default:
      return FALSE;
  }
}

gboolean
gst_gmtp_sockopts_get_property (const GstGMTPSockOpts * o, guint prop_id,
    GValue * value)
{
  switch (prop_id) {
    case GMTP_PROP_FLOWNAME:
      g_value_set_string (value, o->flowname);
      return TRUE;
    case GMTP_PROP_MAX_TX_RATE:
      g_value_set_uint (value, o->max_tx_rate);
      return TRUE;
    case GMTP_PROP_MEDIA_RATE:
      g_value_set_uint (value, o->media_rate);
      return TRUE;
    case GMTP_PROP_TRANSPORT:
      g_value_set_enum (value, o->transport);
      return TRUE;
    case GMTP_PROP_RELAY:
      g_value_set_string (value, o->relay ? o->relay : "");
      return TRUE;
    default:
      return FALSE;
  }
}
