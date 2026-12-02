/* SPDX-License-Identifier: AGPL-3.0-only */
/*
 * Loopback test: appsrc ! gmtpserversink (transport=udp) and
 * gmtpclientsrc (transport=udp) ! appsink, on 127.0.0.1.
 *
 * Built with gst_element_factory_make() rather than gst_parse_launch() so
 * we hold direct element pointers (no name lookup) and fail with a clear
 * error if the plugin did not load.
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

static GstElement *
make_element (const char *factory, const char *name)
{
  GstElement *e = gst_element_factory_make (factory, name);

  if (!e)
    g_printerr ("gst_element_factory_make(%s) failed "
        "(is GST_PLUGIN_PATH pointing at libgstgmtp?)\n", factory);
  return e;
}

static GstPipeline *
make_server (int port, GstElement ** snk_out)
{
  GstElement *pipe, *src, *snk;
  GstCaps *caps;

  pipe = gst_pipeline_new ("server");
  src = make_element ("appsrc", "src");
  snk = make_element ("gmtpserversink", "snk");
  if (!pipe || !src || !snk) {
    if (pipe)
      gst_object_unref (pipe);
    if (src)
      gst_object_unref (src);
    if (snk)
      gst_object_unref (snk);
    return NULL;
  }

  caps = gst_caps_from_string ("application/octet-stream");
  g_object_set (src,
      "is-live", TRUE,
      "format", GST_FORMAT_TIME,
      "block", TRUE,
      "caps", caps, NULL);
  gst_caps_unref (caps);

  gst_util_set_object_arg (G_OBJECT (snk), "transport", "udp");
  g_object_set (snk,
      "port", port,
      "min-clients", (guint) 0,
      "wait-connections", TRUE,
      "flowname", FLOW,
      "chunk-size", (guint) 400, NULL);
  gst_base_sink_set_async_enabled (GST_BASE_SINK (snk), FALSE);

  gst_bin_add_many (GST_BIN (pipe), src, snk, NULL);
  if (!gst_element_link (src, snk)) {
    g_printerr ("server: failed to link appsrc to gmtpserversink\n");
    gst_object_unref (pipe);
    return NULL;
  }

  *snk_out = GST_ELEMENT (gst_object_ref (snk));
  return GST_PIPELINE (pipe);
}

static GstPipeline *
make_client (int port)
{
  GstElement *pipe, *src, *appsink;
  GstCaps *caps;

  pipe = gst_pipeline_new ("client");
  src = make_element ("gmtpclientsrc", "src");
  appsink = make_element ("appsink", "sink");
  if (!pipe || !src || !appsink) {
    if (pipe)
      gst_object_unref (pipe);
    if (src)
      gst_object_unref (src);
    if (appsink)
      gst_object_unref (appsink);
    return NULL;
  }

  caps = gst_caps_from_string ("application/octet-stream");
  gst_util_set_object_arg (G_OBJECT (src), "transport", "udp");
  g_object_set (src,
      "host", "127.0.0.1",
      "port", port,
      "flowname", FLOW,
      "connect-retries", (guint) 30,
      "idle-timeout", (guint) 3,
      "caps", caps, NULL);
  gst_caps_unref (caps);

  g_object_set (appsink, "sync", FALSE, "max-buffers", (guint) 32,
      "drop", FALSE, NULL);
  /* Live sources do not preroll; appsink must not wait for a buffer. */
  gst_base_sink_set_async_enabled (GST_BASE_SINK (appsink), FALSE);

  gst_bin_add_many (GST_BIN (pipe), src, appsink, NULL);
  if (!gst_element_link (src, appsink)) {
    g_printerr ("client: failed to link gmtpclientsrc to appsink\n");
    gst_object_unref (pipe);
    return NULL;
  }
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

  if (!G_IS_OBJECT (snk)) {
    g_printerr ("wait_clients: sink is not a GObject\n");
    return -1;
  }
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
  GstPipeline *server = NULL, *client = NULL;
  GstElement *appsrc, *appsink, *snk = NULL;
  int port, i, rc = 1;
  guint64 got = 0;

  (void) argv;
  gst_init (&argc, &argv);
  port = pick_port ();
  if (port <= 0) {
    g_printerr ("could not pick a UDP port\n");
    return 1;
  }

  server = make_server (port, &snk);
  client = make_client (port);
  if (!server || !client || !snk)
    goto out;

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

  if (wait_clients (snk, 8000) != 0) {
    g_printerr ("timed out waiting for the client to connect on port %d\n",
        port);
    goto out;
  }

  appsrc = gst_bin_get_by_name (GST_BIN (server), "src");
  if (!appsrc) {
    g_printerr ("server appsrc disappeared from the pipeline\n");
    goto out;
  }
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
  if (!appsink) {
    g_printerr ("client appsink disappeared from the pipeline\n");
    goto out;
  }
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
  if (snk)
    gst_object_unref (snk);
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
