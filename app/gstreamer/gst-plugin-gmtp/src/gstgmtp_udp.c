/* SPDX-License-Identifier: AGPL-3.0-only */
/*
 * gst-plugin-gmtp: portable libgmtp (GMTP-over-UDP) backend.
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

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <netinet/in.h>
#endif

#define GST_CAT_DEFAULT gmtp_debug

static void
udp_lock (GstGMTPConn * c)
{
  if (c && c->lock)
    g_mutex_lock (c->lock);
}

static void
udp_unlock (GstGMTPConn * c)
{
  if (c && c->lock)
    g_mutex_unlock (c->lock);
}

static int
parse_hostport (const char *in, char *host, size_t host_cap, guint16 * port)
{
  char tmp[256];
  char *colon, *end = NULL;
  unsigned long p;

  if (!in || !host || !port || host_cap == 0)
    return GMTP_EINVAL;
  g_strlcpy (tmp, in, sizeof (tmp));
  if (tmp[0] == '[') {
    char *rb = strchr (tmp, ']');

    if (!rb || rb[1] != ':')
      return GMTP_EINVAL;
    *rb = 0;
    g_strlcpy (host, tmp + 1, host_cap);
    p = strtoul (rb + 2, &end, 10);
  } else {
    colon = strrchr (tmp, ':');
    if (!colon || strchr (tmp, ':') != colon)
      return GMTP_EINVAL;
    *colon = 0;
    g_strlcpy (host, tmp, host_cap);
    p = strtoul (colon + 1, &end, 10);
  }
  if (!end || *end || p > 65535ul)
    return GMTP_EINVAL;
  *port = (guint16) p;
  return GMTP_OK;
}

static int
fill_endpoint (const char *host, guint16 port, struct gmtp_lib_endpoint *ep)
{
  struct addrinfo hints, *res = NULL, *rp;
  int rc;

  memset (ep, 0, sizeof (*ep));
  ep->port = port;
  memset (&hints, 0, sizeof (hints));
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_DGRAM;
  rc = getaddrinfo (host, NULL, &hints, &res);
  if (rc != 0 || !res)
    return GMTP_EHOSTUNREACH;
  for (rp = res; rp; rp = rp->ai_next) {
    if (rp->ai_family == AF_INET) {
      const struct sockaddr_in *s =
          (const struct sockaddr_in *) rp->ai_addr;
      ep->family = 4;
      memcpy (ep->addr, &s->sin_addr, 4);
      freeaddrinfo (res);
      return GMTP_OK;
    }
    if (rp->ai_family == AF_INET6) {
      const struct sockaddr_in6 *s =
          (const struct sockaddr_in6 *) rp->ai_addr;
      ep->family = 6;
      memcpy (ep->addr, &s->sin6_addr, 16);
      ep->scope_id = s->sin6_scope_id;
      freeaddrinfo (res);
      return GMTP_OK;
    }
  }
  freeaddrinfo (res);
  return GMTP_EHOSTUNREACH;
}

static void
apply_sockopts (GstElement * element, gmtp_socket * s,
    const GstGMTPSockOpts * o)
{
  uint8_t flow[GMTP_LIB_FLOWNAME_LEN];
  int rc;

  memset (flow, 0, sizeof (flow));
  if (o && o->flowname)
    memcpy (flow, o->flowname, MIN (strlen (o->flowname), sizeof (flow)));
  rc = gmtp_setsockopt (s, GMTP_SO_FLOWNAME, flow, sizeof (flow));
  if (rc != GMTP_OK)
    GST_WARNING_OBJECT (element, "setsockopt FLOWNAME failed: %s",
        gmtp_lib_strerror (rc));

  if (o && o->relay && o->relay[0] != '\0') {
    char host[256];
    guint16 port = 0;
    struct gmtp_lib_endpoint ep;

    if (parse_hostport (o->relay, host, sizeof (host), &port) == GMTP_OK &&
        fill_endpoint (host, port, &ep) == GMTP_OK) {
      rc = gmtp_setsockopt (s, GMTP_SO_RELAY, &ep, sizeof (ep));
      if (rc != GMTP_OK)
        GST_WARNING_OBJECT (element, "setsockopt RELAY failed: %s",
            gmtp_lib_strerror (rc));
    } else {
      GST_WARNING_OBJECT (element, "could not parse relay \"%s\" "
          "(expected host:port or [IPv6]:port)", o->relay);
    }
  }
}

static GstGMTPConn *
conn_from_socket (gmtp_socket * s, GMutex * lock, gboolean own_lock)
{
  GstGMTPConn *c = gst_gmtp_conn_alloc (GST_GMTP_TRANSPORT_UDP);

  c->sock = s;
  if (lock) {
    c->lock = lock;
    c->own_lock = own_lock;
  } else {
    c->lock = g_new (GMutex, 1);
    g_mutex_init (c->lock);
    c->own_lock = TRUE;
  }
  return c;
}

GstGMTPConn *
gst_gmtp_udp_listen (GstElement * element, int port, const GstGMTPSockOpts * o)
{
  gmtp_socket *s;
  int rc;

  if (gmtp_lib_init () != GMTP_OK) {
    GST_ELEMENT_ERROR (element, RESOURCE, OPEN_READ_WRITE, (NULL),
        ("gmtp_lib_init failed"));
    return NULL;
  }
  s = gmtp_socket_new (0);
  if (!s) {
    GST_ELEMENT_ERROR (element, RESOURCE, OPEN_READ_WRITE, (NULL),
        ("gmtp_socket_new failed"));
    return NULL;
  }
  apply_sockopts (element, s, o);
  rc = gmtp_bind (s, NULL, (uint16_t) port);
  if (rc != GMTP_OK) {
    GST_ELEMENT_ERROR (element, RESOURCE, OPEN_READ_WRITE, (NULL),
        ("bind to UDP port %d failed: %s", port, gmtp_lib_strerror (rc)));
    gmtp_socket_free (s);
    return NULL;
  }
  rc = gmtp_listen (s, GMTP_BACKLOG);
  if (rc != GMTP_OK) {
    GST_ELEMENT_ERROR (element, RESOURCE, OPEN_READ_WRITE, (NULL),
        ("gmtp_listen failed: %s", gmtp_lib_strerror (rc)));
    gmtp_socket_free (s);
    return NULL;
  }
  (void) gmtp_set_recv_timeout (s, GMTP_POLL_MS);
  GST_INFO_OBJECT (element, "GMTP-over-UDP server listening on port %d", port);
  return conn_from_socket (s, NULL, TRUE);
}

GstGMTPConn *
gst_gmtp_udp_accept (GstElement * element, GstGMTPConn * listen,
    gint timeout_ms)
{
  gmtp_socket *c;
  GstGMTPConn *out;

  if (!listen || !listen->sock)
    return NULL;
  /*
   * Accept must not hold the shared UDP lock while it blocks: the
   * accepted sockets share that lock with the listener, and render()
   * sends on them. A blocking accept would stall the stream.
   */
  udp_lock (listen);
  (void) gmtp_set_nonblock (listen->sock, 1);
  c = gmtp_accept (listen->sock);
  (void) gmtp_set_nonblock (listen->sock, 0);
  udp_unlock (listen);
  if (!c) {
    if (timeout_ms > 0)
      g_usleep ((gulong) timeout_ms * 1000);
    return NULL;
  }
  GST_INFO_OBJECT (element, "accepted GMTP-over-UDP client");
  out = conn_from_socket (c, listen->lock, FALSE);
  return out;
}

GstGMTPConn *
gst_gmtp_udp_connect (GstElement * element, const gchar * host, int port,
    guint retries, volatile gint * unlock, const GstGMTPSockOpts * o)
{
  const gchar *dest_host = host;
  int dest_port = port;
  char relay_host[256];
  guint16 relay_port = 0;
  guint t;

  if (gmtp_lib_init () != GMTP_OK) {
    GST_ELEMENT_ERROR (element, RESOURCE, OPEN_READ, (NULL),
        ("gmtp_lib_init failed"));
    return NULL;
  }
  if (o && o->relay && o->relay[0] != '\0') {
    if (parse_hostport (o->relay, relay_host, sizeof (relay_host),
            &relay_port) == GMTP_OK) {
      dest_host = relay_host;
      dest_port = (int) relay_port;
      GST_INFO_OBJECT (element, "connecting via relay %s:%u", dest_host,
          (unsigned) dest_port);
    } else {
      GST_ELEMENT_ERROR (element, RESOURCE, OPEN_READ, (NULL),
          ("invalid relay \"%s\" (expected host:port or [IPv6]:port)",
              o->relay));
      return NULL;
    }
  }

  for (t = 0; t <= retries; t++) {
    gmtp_socket *s = gmtp_socket_new (0);
    int rc;

    if (!s)
      break;
    apply_sockopts (element, s, o);
    (void) gmtp_set_recv_timeout (s, 1000);
    rc = gmtp_connect (s, dest_host, (uint16_t) dest_port);
    if (rc == GMTP_OK) {
      GST_INFO_OBJECT (element, "connected to %s:%d on try %u (udp)",
          dest_host, dest_port, t + 1);
      (void) gmtp_set_recv_timeout (s, GMTP_POLL_MS);
      return conn_from_socket (s, NULL, TRUE);
    }
    GST_DEBUG_OBJECT (element, "connect to %s:%d failed (%s), try %u",
        dest_host, dest_port, gmtp_lib_strerror (rc), t + 1);
    gmtp_socket_free (s);
    if (unlock && g_atomic_int_get (unlock))
      break;
    if (t < retries)
      g_usleep (G_USEC_PER_SEC);
  }
  GST_ELEMENT_ERROR (element, RESOURCE, OPEN_READ, (NULL),
      ("Could not connect to GMTP-over-UDP peer %s:%d", dest_host, dest_port));
  return NULL;
}

void
gst_gmtp_udp_close (GstElement * element, GstGMTPConn * conn)
{
  GST_DEBUG_OBJECT (element, "closing libgmtp socket");
  udp_lock (conn);
  if (conn->sock) {
    gmtp_socket_free (conn->sock);
    conn->sock = NULL;
  }
  udp_unlock (conn);
  if (conn->own_lock && conn->lock) {
    g_mutex_clear (conn->lock);
    g_free (conn->lock);
    conn->lock = NULL;
    conn->own_lock = FALSE;
  }
}

guint
gst_gmtp_udp_mss (GstElement * element, GstGMTPConn * conn)
{
  uint32_t mss = 0;
  size_t len = sizeof (mss);
  int rc;

  udp_lock (conn);
  rc = gmtp_getsockopt (conn->sock, GMTP_SO_CUR_MSS, &mss, &len);
  udp_unlock (conn);
  if (rc != GMTP_OK || mss == 0 || mss > GMTP_MAX_CHUNK_SIZE) {
    GST_DEBUG_OBJECT (element, "no usable MSS from libgmtp, assume 1152");
    return 1152;
  }
  return (guint) mss;
}

GstFlowReturn
gst_gmtp_udp_read_buffer (GstElement * element, GstGMTPConn * conn,
    guint idle_timeout_s, gboolean have_data, volatile gint * unlock,
    GstBuffer ** buf)
{
  guint8 tmp[GMTP_RECV_BUF_SIZE];
  gint64 idle_since = g_get_monotonic_time ();
  int n;

  *buf = NULL;
  for (;;) {
    if (unlock && g_atomic_int_get (unlock))
      return GST_FLOW_FLUSHING;
    udp_lock (conn);
    (void) gmtp_set_recv_timeout (conn->sock, GMTP_POLL_MS);
    n = gmtp_recv (conn->sock, tmp, sizeof (tmp));
    if (n < 0)
      conn->last_err = n;
    udp_unlock (conn);
    if (n == GMTP_ETIMEDOUT || n == GMTP_EAGAIN) {
      if (idle_timeout_s > 0 && have_data &&
          g_get_monotonic_time () - idle_since >
          (gint64) idle_timeout_s * G_USEC_PER_SEC) {
        GST_INFO_OBJECT (element, "no data for %u s, sending EOS",
            idle_timeout_s);
        return GST_FLOW_EOS;
      }
      continue;
    }
    if (n == GMTP_ECONNRESET || n == GMTP_ENOTCONN) {
      GST_INFO_OBJECT (element, "GMTP-over-UDP connection closed, EOS");
      return GST_FLOW_EOS;
    }
    if (n < 0) {
      GST_ELEMENT_ERROR (element, RESOURCE, READ, (NULL),
          ("gmtp_recv failed: %s", gmtp_lib_strerror (n)));
      return GST_FLOW_ERROR;
    }
    if (n == 0) {
      GST_INFO_OBJECT (element, "GMTP-over-UDP connection closed by peer, EOS");
      return GST_FLOW_EOS;
    }
    *buf = gst_buffer_new_memdup (tmp, (gsize) n);
    return GST_FLOW_OK;
  }
}

gssize
gst_gmtp_udp_send_chunks (GstElement * element, GstGMTPConn * conn,
    const guint8 * data, gsize size, guint chunk, guint64 * bytes_out)
{
  gssize pkts = 0;
  gsize off = 0;

  (void) element;
  if (chunk == 0 || chunk > GMTP_MAX_CHUNK_SIZE)
    chunk = GMTP_MAX_CHUNK_SIZE;
  while (off < size) {
    gsize len = MIN (chunk, size - off);
    int n;

    udp_lock (conn);
    n = gmtp_send (conn->sock, data + off, len);
    if (n < 0)
      conn->last_err = n;
    udp_unlock (conn);
    if (n < 0)
      return -1;
    off += (gsize) n;
    pkts++;
    if (bytes_out)
      *bytes_out += (guint64) n;
  }
  return pkts;
}
