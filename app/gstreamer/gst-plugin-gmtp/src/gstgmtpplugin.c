/* SPDX-License-Identifier: AGPL-3.0-only */
/*
 * gst-plugin-gmtp: GStreamer elements for the Global Media Transmission
 * Protocol (SOCK_GMTP, IPPROTO_GMTP 254, SOL_GMTP 300).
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

#include "gstgmtpclientsrc.h"
#include "gstgmtpserversink.h"
#include "gstgmtpclientsink.h"
#include "gstgmtpserversrc.h"

GST_DEBUG_CATEGORY (gmtp_debug);

static gboolean
plugin_init (GstPlugin * plugin)
{
  GST_DEBUG_CATEGORY_INIT (gmtp_debug, "gmtp", 0, "GMTP calls");

  return gst_element_register (plugin, "gmtpclientsrc", GST_RANK_NONE,
      GST_TYPE_GMTP_CLIENT_SRC)
      && gst_element_register (plugin, "gmtpserversink", GST_RANK_NONE,
      GST_TYPE_GMTP_SERVER_SINK)
      && gst_element_register (plugin, "gmtpclientsink", GST_RANK_NONE,
      GST_TYPE_GMTP_CLIENT_SINK)
      && gst_element_register (plugin, "gmtpserversrc", GST_RANK_NONE,
      GST_TYPE_GMTP_SERVER_SRC);
}

#ifndef GST_LICENSE
#define GST_LICENSE "AGPL"
#endif

GST_PLUGIN_DEFINE (GST_VERSION_MAJOR, GST_VERSION_MINOR, gmtp,
    "Transfer data over the network with GMTP", plugin_init, VERSION,
    GST_LICENSE, "gst-plugin-gmtp", "https://github.com/leandromsales/gmtp")
