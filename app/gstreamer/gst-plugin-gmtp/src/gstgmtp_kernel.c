/* SPDX-License-Identifier: AGPL-3.0-only */
/*
 * gst-plugin-gmtp: Linux kernel SOCK_GMTP backend.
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
#include "gstgmtp_common.h"

#include <errno.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>

/* SOCK_GMTP, IPPROTO_GMTP, SOL_GMTP and the sockopt numbers. */
#include "../../../include/gmtp.h"

#define GST_CAT_DEFAULT gmtp_debug

static gchar *
host_to_ip (GstElement * element, const gchar * host)
{
  struct addrinfo hints, *res = NULL;
  struct in_addr addr;
  char buf[INET_ADDRSTRLEN];
  gchar *ip;

  if (inet_aton (host, &addr))
    return g_strdup (host);

  memset (&hints, 0, sizeof (hints));
  hints.ai_family = AF_INET;
  if (getaddrinfo (host, NULL, &hints, &res) != 0 || res == NULL) {
    GST_ELEMENT_ERROR (element, RESOURCE, NOT_FOUND, (NULL),
        ("Could not find IP address for host \"%s\".", host));
    return NULL;
  }
  inet_ntop (AF_INET, &((struct sockaddr_in *) res->ai_addr)->sin_addr, buf,
      sizeof (buf));
  ip = g_strdup (buf);
  freeaddrinfo (res);
  return ip;
}

static void
apply_sockopts (GstElement * element, int fd, const GstGMTPSockOpts * o)
{
  char flow[GMTP_FLOWNAME_LEN];
  int v;

  memset (flow, 0, sizeof (flow));
  if (o->flowname)
    memcpy (flow, o->flowname, MIN (strlen (o->flowname), sizeof (flow)));
  if (setsockopt (fd, SOL_GMTP, GMTP_SOCKOPT_FLOWNAME, flow, sizeof (flow)) < 0)
    GST_WARNING_OBJECT (element, "setsockopt FLOWNAME failed: %s",
        g_strerror (errno));

  if (o->max_tx_rate > 0) {
    v = (int) MIN (o->max_tx_rate, (guint) G_MAXINT);
    if (setsockopt (fd, SOL_GMTP, GMTP_SOCKOPT_MAX_TX_RATE, &v, sizeof (v)) < 0)
      GST_WARNING_OBJECT (element, "setsockopt MAX_TX_RATE failed: %s",
          g_strerror (errno));
  }
  if (o->media_rate > 0) {
    v = (int) MIN (o->media_rate, (guint) G_MAXINT);
    if (setsockopt (fd, SOL_GMTP, GMTP_SOCKOPT_MEDIA_RATE, &v, sizeof (v)) < 0)
      GST_WARNING_OBJECT (element, "setsockopt MEDIA_RATE failed: %s",
          g_strerror (errno));
  }
}

static int
create_socket (GstElement * element, const GstGMTPSockOpts * o, gboolean quiet)
{
  int proto = gmtp_ipproto ();
  int fd = socket (AF_INET, SOCK_GMTP, proto);

  if (fd < 0) {
    if (!quiet)
      GST_ELEMENT_ERROR (element, RESOURCE, OPEN_READ_WRITE, (NULL),
          ("socket(AF_INET, SOCK_GMTP=%d, IPPROTO_GMTP=%d) failed: %s. "
              "Is this a kernel with CONFIG_GMTP on the same IP protocol "
              "(100 by default, 254 with GMTP_IPPROTO=254)?", SOCK_GMTP, proto,
              g_strerror (errno)));
    return -1;
  }
  apply_sockopts (element, fd, o);
  return fd;
}

gboolean
gst_gmtp_kernel_probe (void)
{
  int fd = socket (AF_INET, SOCK_GMTP, gmtp_ipproto ());

  if (fd < 0)
    return FALSE;
  close (fd);
  return TRUE;
}

GstGMTPConn *
gst_gmtp_kernel_listen (GstElement * element, int port,
    const GstGMTPSockOpts * o)
{
  struct sockaddr_in sin;
  int one = 1;
  int fd = create_socket (element, o, FALSE);
  GstGMTPConn *c;

  if (fd < 0)
    return NULL;
  setsockopt (fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof (one));
  memset (&sin, 0, sizeof (sin));
  sin.sin_family = AF_INET;
  sin.sin_port = htons (port);
  sin.sin_addr.s_addr = htonl (INADDR_ANY);
  if (bind (fd, (struct sockaddr *) &sin, sizeof (sin)) < 0) {
    GST_ELEMENT_ERROR (element, RESOURCE, OPEN_READ_WRITE, (NULL),
        ("bind to port %d failed: %s", port, g_strerror (errno)));
    close (fd);
    return NULL;
  }
  if (listen (fd, GMTP_BACKLOG) < 0) {
    GST_ELEMENT_ERROR (element, RESOURCE, OPEN_READ_WRITE, (NULL),
        ("listen failed: %s", g_strerror (errno)));
    close (fd);
    return NULL;
  }
  GST_INFO_OBJECT (element, "GMTP kernel server listening on port %d", port);
  c = gst_gmtp_conn_alloc (GST_GMTP_TRANSPORT_KERNEL);
  c->fd = fd;
  return c;
}

GstGMTPConn *
gst_gmtp_kernel_accept (GstElement * element, GstGMTPConn * listen,
    gint timeout_ms)
{
  struct pollfd p;
  struct sockaddr_in cli;
  socklen_t len = sizeof (cli);
  int r, fd;
  GstGMTPConn *c;

  if (!listen || listen->fd < 0)
    return NULL;
  p.fd = listen->fd;
  p.events = POLLIN;
  p.revents = 0;
  r = poll (&p, 1, timeout_ms);
  if (r <= 0)
    return NULL;
  fd = accept (listen->fd, (struct sockaddr *) &cli, &len);
  if (fd < 0) {
    GST_DEBUG_OBJECT (element, "accept failed: %s", g_strerror (errno));
    return NULL;
  }
  GST_INFO_OBJECT (element, "accepted GMTP client fd %d from %s:%d", fd,
      inet_ntoa (cli.sin_addr), ntohs (cli.sin_port));
  c = gst_gmtp_conn_alloc (GST_GMTP_TRANSPORT_KERNEL);
  c->fd = fd;
  return c;
}

GstGMTPConn *
gst_gmtp_kernel_connect (GstElement * element, const gchar * host, int port,
    guint retries, volatile gint * unlock, const GstGMTPSockOpts * o)
{
  struct sockaddr_in sin;
  gchar *ip;
  guint t;

  ip = host_to_ip (element, host);
  if (!ip)
    return NULL;
  memset (&sin, 0, sizeof (sin));
  sin.sin_family = AF_INET;
  sin.sin_port = htons (port);
  inet_pton (AF_INET, ip, &sin.sin_addr);

  for (t = 0; t <= retries; t++) {
    int fd = create_socket (element, o, t > 0);

    if (fd < 0)
      break;
    if (connect (fd, (struct sockaddr *) &sin, sizeof (sin)) == 0) {
      GstGMTPConn *c = gst_gmtp_conn_alloc (GST_GMTP_TRANSPORT_KERNEL);

      GST_INFO_OBJECT (element, "connected to %s:%d on try %u (kernel)", ip,
          port, t + 1);
      g_free (ip);
      c->fd = fd;
      return c;
    }
    GST_DEBUG_OBJECT (element, "connect to %s:%d failed (%s), try %u", ip,
        port, g_strerror (errno), t + 1);
    close (fd);
    if (unlock && g_atomic_int_get (unlock))
      break;
    if (t < retries)
      g_usleep (G_USEC_PER_SEC);
  }
  GST_ELEMENT_ERROR (element, RESOURCE, OPEN_READ, (NULL),
      ("Could not connect to GMTP server %s:%d", ip, port));
  g_free (ip);
  return NULL;
}

void
gst_gmtp_kernel_close (GstElement * element, GstGMTPConn * conn)
{
  if (conn->fd >= 0) {
    GST_DEBUG_OBJECT (element, "closing kernel socket %d", conn->fd);
    close (conn->fd);
    conn->fd = -1;
  }
}

guint
gst_gmtp_kernel_mss (GstElement * element, GstGMTPConn * conn)
{
  int mss = 0;
  socklen_t len = sizeof (mss);

  if (getsockopt (conn->fd, SOL_GMTP, GMTP_SOCKOPT_GET_CUR_MSS, &mss,
          &len) < 0 || mss <= 0 || mss > 65535) {
    GST_DEBUG_OBJECT (element, "no usable MSS from the socket, assume 1400");
    return GMTP_MAX_CHUNK_SIZE;
  }
  return (guint) mss;
}

GstFlowReturn
gst_gmtp_kernel_read_buffer (GstElement * element, GstGMTPConn * conn,
    guint idle_timeout_s, gboolean have_data, volatile gint * unlock,
    GstBuffer ** buf)
{
  guint8 tmp[GMTP_RECV_BUF_SIZE];
  gint64 idle_since = g_get_monotonic_time ();
  ssize_t n;

  *buf = NULL;
  for (;;) {
    struct pollfd p = { conn->fd, POLLIN, 0 };
    int r;

    if (unlock && g_atomic_int_get (unlock))
      return GST_FLOW_FLUSHING;
    r = poll (&p, 1, GMTP_POLL_MS);
    if (r < 0) {
      if (errno == EINTR)
        continue;
      GST_ELEMENT_ERROR (element, RESOURCE, READ, (NULL),
          ("poll failed: %s", g_strerror (errno)));
      return GST_FLOW_ERROR;
    }
    if (r == 0) {
      if (idle_timeout_s > 0 && have_data &&
          g_get_monotonic_time () - idle_since >
          (gint64) idle_timeout_s * G_USEC_PER_SEC) {
        GST_INFO_OBJECT (element, "no data for %u s, sending EOS",
            idle_timeout_s);
        return GST_FLOW_EOS;
      }
      continue;
    }
    n = recv (conn->fd, tmp, sizeof (tmp), 0);
    if (n < 0) {
      if (errno == EINTR || errno == EAGAIN)
        continue;
      GST_ELEMENT_ERROR (element, RESOURCE, READ, (NULL),
          ("recv failed: %s", g_strerror (errno)));
      return GST_FLOW_ERROR;
    }
    if (n == 0) {
      GST_INFO_OBJECT (element, "GMTP connection closed by peer, EOS");
      return GST_FLOW_EOS;
    }
    *buf = gst_buffer_new_memdup (tmp, (gsize) n);
    return GST_FLOW_OK;
  }
}

gssize
gst_gmtp_kernel_send_chunks (GstElement * element, GstGMTPConn * conn,
    const guint8 * data, gsize size, guint chunk, guint64 * bytes_out)
{
  gssize pkts = 0;
  gsize off = 0;

  (void) element;
  if (chunk == 0 || chunk > GMTP_MAX_CHUNK_SIZE)
    chunk = GMTP_MAX_CHUNK_SIZE;
  while (off < size) {
    gsize len = MIN (chunk, size - off);
    ssize_t n = send (conn->fd, data + off, len, MSG_NOSIGNAL);

    if (n < 0) {
      if (errno == EINTR)
        continue;
      return -1;
    }
    off += (gsize) n;
    pkts++;
    if (bytes_out)
      *bytes_out += (guint64) n;
  }
  return pkts;
}
