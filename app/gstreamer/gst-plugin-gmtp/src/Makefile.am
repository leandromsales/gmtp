# SPDX-License-Identifier: AGPL-3.0-only
plugin_LTLIBRARIES = libgstgmtp.la

libgstgmtp_la_SOURCES = gstgmtpplugin.c \
	gstgmtp.c \
	gstgmtp_kernel.c \
	gstgmtpserversink.c \
	gstgmtpserversrc.c \
	gstgmtpclientsink.c \
	gstgmtpclientsrc.c

libgstgmtp_la_CFLAGS = $(GST_CFLAGS) -I$(top_srcdir)/../../include
libgstgmtp_la_LIBADD = $(GST_LIBS)
libgstgmtp_la_LDFLAGS = $(GST_PLUGIN_LDFLAGS)
libgstgmtp_la_LIBTOOLFLAGS = --tag=disable-static

noinst_HEADERS = gstgmtp.h \
	gstgmtp_backend.h \
	gstgmtp_common.h \
	gstgmtpserversink.h \
	gstgmtpserversrc.h \
	gstgmtpclientsink.h \
	gstgmtpclientsrc.h
