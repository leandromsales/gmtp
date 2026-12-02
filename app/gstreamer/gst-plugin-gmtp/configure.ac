dnl SPDX-License-Identifier: AGPL-3.0-only
AC_PREREQ([2.69])
AC_INIT([gst-plugin-gmtp],[0.5.0],[https://github.com/leandromsales/gmtp/issues])

GST_REQUIRED=1.20.0

AC_CONFIG_SRCDIR([src/gstgmtpplugin.c])
AC_CONFIG_HEADERS([config.h])
AC_CONFIG_MACRO_DIR([m4])
AC_CONFIG_AUX_DIR([build-aux])

AM_INIT_AUTOMAKE([1.14 foreign subdir-objects])
AM_SILENT_RULES([yes])

AC_PROG_CC
LT_PREREQ([2.4])
LT_INIT([disable-static])

PKG_PROG_PKG_CONFIG
PKG_CHECK_MODULES(GST, [
  gstreamer-1.0 >= $GST_REQUIRED
  gstreamer-base-1.0 >= $GST_REQUIRED
], [], [
  AC_MSG_ERROR([GStreamer >= $GST_REQUIRED development files are missing.
On Debian/Ubuntu: apt install libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev])
])

GST_CFLAGS="$GST_CFLAGS -Wall -Wextra -Wno-unused-parameter"
AC_DEFINE([HAVE_GMTP_KERNEL],[1],[Linux kernel SOCK_GMTP backend])
AC_SUBST(GST_CFLAGS)
AC_SUBST(GST_LIBS)

if test "x${prefix}" = "x$HOME"; then
  plugindir="$HOME/.local/share/gstreamer-1.0/plugins"
else
  plugindir="\$(libdir)/gstreamer-1.0"
fi
AC_SUBST(plugindir)

GST_PLUGIN_LDFLAGS='-module -avoid-version -export-symbols-regex [_]*\(gst_\|Gst\|GST_\).*'
AC_SUBST(GST_PLUGIN_LDFLAGS)

AC_CONFIG_FILES([Makefile src/Makefile])
AC_OUTPUT
