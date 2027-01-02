# Recorded GStreamer demo

`gstreamer-gmtp-demo.mp4` is the demo published at <https://leandro.world/gmtp/demo/gstreamer-gmtp-demo.mp4>. The source of that site is versioned in [`leandromsales/bot-gmtp`](https://github.com/leandromsales/bot-gmtp) at `site/gmtp/demo/gstreamer-gmtp-demo.mp4`.

This copy was recorded on 2 January 2027 from the current `main`, with IP protocol 100 (the IANA number of GMTP) instead of the experimental protocol number shown by the previous recording.

1. Kernel: `ci/kernel-build.sh --arch x86_64 --target bzImage --base qemu-demo`, Linux 7.3.0-rc5 with `CONFIG_GMTP_IPPROTO=100`.
2. Run: `GMTP_IPPROTO=100 ./run-qemu-demo.sh --kernel <bzImage> --relay off --clients 1 --seconds 10`, QEMU TCG, same as the original demo. The client `gmtpclientsrc` received 984 datagrams, 1,294,568 bytes, MD5-identical to the file sent by the server, with 0 decode errors. Every IPv4 packet on the server segment of `segA-server.pcap` is IP protocol 100.
3. The MP4 was encoded from the file written by the receiver, `out/c1-received.ts`. The top caption, "Streamed live over GMTP (IP proto 100) + GStreamer", is burned in by [`make-clip.sh`](../make-clip.sh). The bottom caption, "Received by gmtpclientsrc in a QEMU guest (Linux 7.3.0-rc5 + GMTP)", was added with ffmpeg `drawtext` during the conversion to MP4.

Format: 10.0 s, 640x360, 30 fps, H.264 Constrained Baseline, AAC LC 48 kHz stereo.
