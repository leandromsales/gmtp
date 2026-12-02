# gst-gmtp

The portable GStreamer plugin lives in
[`app/gstreamer/gst-plugin-gmtp/`](../../app/gstreamer/gst-plugin-gmtp/),
so the existing Autotools artefact path used by
`app/gstreamer/demo/run-qemu-demo.sh` (`src/.libs/libgstgmtp.so`) and the
QEMU interop job stay valid.

Issue [#66](https://github.com/leandromsales/gmtp/issues/66) adds the
libgmtp (GMTP-over-UDP) backend and a Meson build in that tree, which is
also the Meson work requested in [#19](https://github.com/leandromsales/gmtp/issues/19).
See [`docs/platforms/gstreamer.md`](../../docs/platforms/gstreamer.md).
