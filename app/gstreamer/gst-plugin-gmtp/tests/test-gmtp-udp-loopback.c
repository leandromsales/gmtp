/* SPDX-License-Identifier: AGPL-3.0-only */
/*
 * Loopback test: appsrc ! gmtpserversink (transport=udp) and
 * gmtpclientsrc (transport=udp) ! appsink, on 127.0.0.1.
 *
 * Copyright (C) 2026 Leandro Melo de Sales <leandroal@gmail.com>
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <gst/gst.h>
#include <gst/app/gstappsrc.h>
#include <gst/app/gstappsink.h>
#include <gst/base/gstbasesink.h>
#include <string.h>
#include <stdio.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#define NBUFS 8
#define PAYLOAD 400
#define FLOW "testdata12345678"

static int
pick_port (void)
{
  int fd, port = 0;
  struct sockaddr_in a;
  socklen_t len = sizeof (a);

#ifdef _WIN32
  WSADATA wsa;
  if (WSAStartup (MAKEWORD (2, 2), &wsa) != 0)
    return 0;
#endif
  fd = (int) socket (AF_INET, SOCK_DGRAM, 0);
  if (fd < 0)
    return 0;
  memset (&a, 0, sizeof (a));
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl (INADDR_LOOPBACK);
  a.sin_port = 0;
  if (bind (fd, (struct sockaddr *) &a, sizeof (a)) == 0 &&
      getsockname (fd, (struct sockaddr *) &a, &len) == 0)
    port = (int) ntohs (a.sin_port);
#ifdef _WIN32
  closesocket (fd);
#else
  close (fd);
#endif
  return port;
}

static GstPipeline *
make_server (int port)
{
  gchar *desc;
  GstElement *pipe;
  GError *err = NULL;

  desc = g_strdup_printf (
      "appsrc name=src is-live=true format=time block=true "
      "caps=application/octet-stream ! "
      "gmtpserversink name=snk transport=udp port=%d "
      "min-clients=0 wait-connections=true flowname=%s chunk-size=400",
      port, FLOW);
  pipe = gst_parse_launch (desc, &err);
  g_free (desc);
  if (!pipe) {
    g_printerr ("server pipeline: %s\n", err ? err->message : "unknown");
    g_clear_error (&err);
    return NULL;
  }
  return GST_PIPELINE (pipe);
}

static GstPipeline *
make_client (int port)
{
  gchar *desc;
  GstElement *pipe, *appsink;
  GError *err = NULL;

  desc = g_strdup_printf (
      "gmtpclientsrc name=src transport=udp host=127.0.0.1 port=%d "
      "flowname=%s connect-retries=30 idle-timeout=3 "
      "caps=application/octet-stream ! "
      "appsink name=sink sync=false max-buffers=32 drop=false",
      port, FLOW);
  pipe = gst_parse_launch (desc, &err);
  g_free (desc);
  if (!pipe) {
    g_printerr ("client pipeline: %s\n", err ? err->message : "unknown");
    g_clear_error (&err);
    return NULL;
  }
  /* Live sources do not preroll; appsink must not wait for a buffer. */
  appsink = gst_bin_get_by_name (GST_BIN (pipe), "sink");
  gst_base_sink_set_async_enabled (GST_BASE_SINK (appsink), FALSE);
  gst_object_unref (appsink);
  return GST_PIPELINE (pipe);
}

static int
wait_playing (GstElement * pipe, const char *name)
{
  GstState st, pending;
  GstStateChangeReturn r;

  r = gst_element_get_state (pipe, &st, &pending, 5 * GST_SECOND);
  if (r == GST_STATE_CHANGE_FAILURE || st != GST_STATE_PLAYING) {
    g_printerr ("%s did not reach PLAYING (ret=%d state=%d pending=%d)\n",
        name, r, st, pending);
    return -1;
  }
  return 0;
}

static int
wait_clients (GstElement * snk, int timeout_ms)
{
  gint64 deadline = g_get_monotonic_time () + (gint64) timeout_ms * 1000;
  guint n = 0;

  while (g_get_monotonic_time () < deadline) {
    g_object_get (snk, "num-clients", &n, NULL);
    if (n >= 1)
      return 0;
    g_usleep (20 * 1000);
  }
  return -1;
}

int
main (int argc, char **argv)
{
  GstPipeline *server, *client;
  GstElement *appsrc, *appsink, *snk;
  int port, i, rc = 1;
  guint64 got = 0;

  (void) argv;
  gst_init (&argc, &argv);
  port = pick_port ();
  if (port <= 0) {
    g_printerr ("could not pick a UDP port\n");
    return 1;
  }

  server = make_server (port);
  client = make_client (port);
  if (!server || !client)
    return 1;

  if (gst_element_set_state (GST_ELEMENT (server), GST_STATE_PLAYING) ==
      GST_STATE_CHANGE_FAILURE) {
    g_printerr ("server failed to start\n");
    goto out;
  }
  if (gst_element_set_state (GST_ELEMENT (client), GST_STATE_PLAYING) ==
      GST_STATE_CHANGE_FAILURE) {
    g_printerr ("client failed to start\n");
    goto out;
  }
  if (wait_playing (GST_ELEMENT (server), "server") != 0 ||
      wait_playing (GST_ELEMENT (client), "client") != 0)
    goto out;

  snk = gst_bin_get_by_name (GST_BIN (server), "snk");
  if (wait_clients (snk, 8000) != 0) {
    g_printerr ("timed out waiting for the client to connect on port %d\n",
        port);
    gst_object_unref (snk);
    goto out;
  }
  gst_object_unref (snk);

  appsrc = gst_bin_get_by_name (GST_BIN (server), "src");
  for (i = 0; i < NBUFS; i++) {
    GstBuffer *buf = gst_buffer_new_allocate (NULL, PAYLOAD, NULL);
    GstMapInfo map;
    guint8 fill = (guint8) (0xA0 + i);

    gst_buffer_map (buf, &map, GST_MAP_WRITE);
    memset (map.data, fill, PAYLOAD);
    gst_buffer_unmap (buf, &map);
    GST_BUFFER_PTS (buf) = i * GST_SECOND / 10;
    GST_BUFFER_DURATION (buf) = GST_SECOND / 10;
    if (gst_app_src_push_buffer (GST_APP_SRC (appsrc), buf) != GST_FLOW_OK) {
      g_printerr ("appsrc push failed at %d\n", i);
      gst_object_unref (appsrc);
      goto out;
    }
  }
  gst_app_src_end_of_stream (GST_APP_SRC (appsrc));
  gst_object_unref (appsrc);

  appsink = gst_bin_get_by_name (GST_BIN (client), "sink");
  for (i = 0; i < NBUFS; i++) {
    GstSample *sample;
    GstBuffer *buf;
    GstMapInfo map;
    guint8 expect = (guint8) (0xA0 + i);
    gsize j;

    sample = gst_app_sink_try_pull_sample (GST_APP_SINK (appsink),
        3 * GST_SECOND);
    if (!sample) {
      g_printerr ("timed out waiting for datagram %d/%d\n", i + 1, NBUFS);
      gst_object_unref (appsink);
      goto out;
    }
    buf = gst_sample_get_buffer (sample);
    if (!gst_buffer_map (buf, &map, GST_MAP_READ) || map.size != PAYLOAD) {
      g_printerr ("bad buffer %d size %u\n", i,
          buf ? (unsigned) gst_buffer_get_size (buf) : 0);
      if (map.data)
        gst_buffer_unmap (buf, &map);
      gst_sample_unref (sample);
      gst_object_unref (appsink);
      goto out;
    }
    for (j = 0; j < map.size; j++) {
      if (map.data[j] != expect) {
        g_printerr ("payload mismatch at buffer %d offset %u\n", i,
            (unsigned) j);
        gst_buffer_unmap (buf, &map);
        gst_sample_unref (sample);
        gst_object_unref (appsink);
        goto out;
      }
    }
    got += map.size;
    gst_buffer_unmap (buf, &map);
    gst_sample_unref (sample);
  }
  gst_object_unref (appsink);

  if (got != (guint64) NBUFS * PAYLOAD) {
    g_printerr ("received %" G_GUINT64_FORMAT " bytes, expected %d\n", got,
        NBUFS * PAYLOAD);
    goto out;
  }
  g_print ("ok: %d datagrams, %" G_GUINT64_FORMAT
      " bytes over GMTP-over-UDP on 127.0.0.1:%d\n", NBUFS, got, port);
  rc = 0;

out:
  if (server) {
    gst_element_set_state (GST_ELEMENT (server), GST_STATE_NULL);
    gst_object_unref (server);
  }
  if (client) {
    gst_element_set_state (GST_ELEMENT (client), GST_STATE_NULL);
    gst_object_unref (client);
  }
  return rc;
}
