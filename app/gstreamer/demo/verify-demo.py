#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""verify-demo.py <run-dir>: check a run-qemu-demo.sh run.

Counts IPv4 GMTP packets (IP protocol 100, or $GMTP_IPPROTO) in the QEMU pcap dumps, by GMTP
packet type and destination, reads the byte counters that the GMTP
elements log on stop, and runs ffprobe/ffmpeg on every received file.
Writes <run-dir>/summary.json and prints a short report. Exit status 0
only if every client file is a decodable H.264 + AAC MPEG-TS stream.
"""
import collections, glob, json, os, re, struct, subprocess, sys

# IANA protocol 100 by default; GMTP_IPPROTO=254 for experimental kernels.
GMTP_IPPROTO = int(os.environ.get("GMTP_IPPROTO", "100"))

TYPES = ["REQUEST", "REQUESTNOTIFY", "RESPONSE", "REGISTER", "REGISTER_REPLY",
         "ROUTE_NOTIFY", "RELAYQUERY", "RELAYQUERY_REPLY", "DATA", "ACK",
         "DATAACK", "MEDIADESC", "DATAPULL_REQUEST", "DATAPULL_RESPONSE",
         "ELECT_REQUEST", "ELECT_RESPONSE", "CLOSE", "RESET", "FEEDBACK",
         "DELEGATE", "DELEGATE_REPLY", "INVALID"]


def pcap_gmtp(path):
    res = {"packets": 0, "ip_bytes": 0, "by_type": collections.Counter(),
           "by_dst": collections.Counter(), "data_payload_bytes": 0,
           "duplicate_frames_ignored": 0}
    seen = set()
    with open(path, "rb") as f:
        hdr = f.read(24)
        if len(hdr) < 24:
            return res
        endian = "<" if hdr[:4] == b"\xd4\xc3\xb2\xa1" else ">"
        while True:
            ph = f.read(16)
            if len(ph) < 16:
                break
            _, _, incl, _ = struct.unpack(endian + "IIII", ph)
            pkt = f.read(incl)
            if len(pkt) < 34 or pkt[12:14] != b"\x08\x00":
                continue
            ip = pkt[14:]
            ihl = (ip[0] & 0x0F) * 4
            if ip[9] != GMTP_IPPROTO:
                continue
            # QEMU socket-multicast hubs echo a guest's own frames back, so
            # filter-dump can record a frame twice: count each frame once.
            key = bytes(pkt)
            if key in seen:
                res["duplicate_frames_ignored"] += 1
                continue
            seen.add(key)
            tot = struct.unpack(">H", ip[2:4])[0]
            g = ip[ihl:]
            t = (g[0] >> 2) & 0x1F
            name = TYPES[t] if t < len(TYPES) else str(t)
            res["packets"] += 1
            res["ip_bytes"] += tot
            res["by_type"][name] += 1
            res["by_dst"]["%d.%d.%d.%d" % tuple(ip[16:20])] += 1
            if name == "DATA":
                # 36-byte fixed GMTP header + 4-byte data timestamp
                res["data_payload_bytes"] += tot - ihl - 40
    res["by_type"] = dict(res["by_type"])
    res["by_dst"] = dict(res["by_dst"])
    return res


def gst_counter(path, what):
    try:
        txt = open(path, errors="replace").read()
    except OSError:
        return None
    m = re.findall(what, txt)
    return [int(x) if not isinstance(x, tuple) else tuple(map(int, x))
            for x in m][-1] if m else None


def md5(path):
    import hashlib
    return hashlib.md5(open(path, "rb").read()).hexdigest()


def probe(path):
    out = {"file": path, "size_bytes": os.path.getsize(path)}
    j = json.loads(subprocess.run(
        ["ffprobe", "-v", "error", "-count_frames", "-show_format",
         "-show_streams", "-of", "json", path],
        capture_output=True, text=True).stdout or "{}")
    fmt = j.get("format", {})
    out["format"] = fmt.get("format_name")
    out["duration_s"] = float(fmt.get("duration", 0) or 0)
    out["bit_rate_bps"] = int(fmt.get("bit_rate", 0) or 0)
    out["streams"] = []
    for s in j.get("streams", []):
        e = {"codec": s.get("codec_name"), "type": s.get("codec_type"),
             "profile": s.get("profile"),
             "frames": int(s.get("nb_read_frames", 0) or 0)}
        if s.get("codec_type") == "video":
            e.update(width=s.get("width"), height=s.get("height"),
                     pix_fmt=s.get("pix_fmt"), fps=s.get("avg_frame_rate"))
        if s.get("codec_type") == "audio":
            e.update(sample_rate=s.get("sample_rate"),
                     channels=s.get("channels"))
        out["streams"].append(e)
    dec = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-f", "null",
                          "-"], capture_output=True, text=True)
    errs = [l for l in dec.stderr.splitlines() if l.strip()]
    out["decode_errors"] = len(errs)
    out["decode_error_sample"] = errs[:5]
    return out


def main(d):
    o = os.path.join(d, "out")
    summary = {"run_dir": d}
    boot = open(os.path.join(o, "server.boot")).read().split()
    summary["guest_kernel"] = boot[2] if len(boot) > 2 else None
    summary["pcap"] = {os.path.basename(p): pcap_gmtp(p)
                       for p in sorted(glob.glob(os.path.join(d, "*.pcap")))}
    srv = gst_counter(os.path.join(o, "server-gst.txt"),
                      r"stopping: (\d+) buffers, (\d+) datagrams, (\d+) bytes")
    summary["server"] = dict(zip(("buffers", "datagrams", "bytes"), srv)) \
        if srv else None
    sent = os.path.join(o, "server-sent.ts")
    summary["server_sent_md5"] = md5(sent) if os.path.exists(sent) else None
    summary["clients"] = {}
    ok = True
    for f in sorted(glob.glob(os.path.join(o, "c*-received.ts"))):
        c = os.path.basename(f).split("-")[0]
        rx = gst_counter(os.path.join(o, c + "-gst.txt"),
                         r"stopping: (\d+) datagrams, (\d+) bytes received")
        p = probe(f)
        p["md5"] = md5(f)
        p["identical_to_sent"] = p["md5"] == summary["server_sent_md5"]
        p["gst"] = dict(zip(("datagrams", "bytes"), rx)) if rx else None
        codecs = {s["codec"] for s in p["streams"]}
        p["ok"] = ("h264" in codecs and "aac" in codecs
                   and p["duration_s"] > 0 and p["decode_errors"] == 0)
        ok &= p["ok"]
        summary["clients"][c] = p
    if not summary["clients"]:
        ok = False
    summary["ok"] = ok
    json.dump(summary, open(os.path.join(d, "summary.json"), "w"), indent=2)
    print(json.dumps(summary, indent=2))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(os.path.abspath(sys.argv[1])))
