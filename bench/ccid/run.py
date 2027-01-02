#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""CCID comparative benchmark harness (issue #143).

One-command runner for the Linux netns / veth / userspace-impair testbed
and (optionally) the election analyser. See bench/ccid/README.md.
"""
from __future__ import annotations

import argparse
import csv
import json
import os
import shutil
import signal
import subprocess
import sys
import time
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

try:
    import yaml
except ImportError as exc:  # pragma: no cover
    sys.stderr.write(f"run.py requires PyYAML: {exc}\n")
    sys.exit(77)


REPO = Path(__file__).resolve().parents[2]
SANDBOX_ENV = "GMTP_CCID_BENCH_SANDBOX"
DEFAULT_MATRIX = Path(__file__).resolve().parent / "matrix.yaml"
SMOKE_MATRIX = Path(__file__).resolve().parent / "smoke.yaml"
DEFAULT_ART = Path("/workspace/bot-buckets/bot-gmtp/ccid-bench")
SBIN = "/sbin:/usr/sbin:/usr/local/sbin"
LAB_PORT = 61230
METRICS_PORT = 9100


def prepend_sbin() -> None:
    path = os.environ.get("PATH", "")
    if "/sbin" not in path.split(":"):
        os.environ["PATH"] = SBIN + ":" + path


def which(name: str) -> str | None:
    return shutil.which(name)


def run(cmd: list[str], check: bool = True, **kw) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, check=check, **kw)


def load_matrix(path: Path) -> dict:
    data = yaml.safe_load(path.read_text())
    if not isinstance(data, dict) or "cells" not in data or "arms" not in data:
        raise ValueError(f"{path} is not a CCID matrix (need arms + cells)")
    data.setdefault("defaults", {})
    data.setdefault("media", {})
    return data


def cell_arms(matrix: dict, cell: dict) -> list[str]:
    names = cell.get("arms") or list(matrix["arms"].keys())
    return list(names)


def media_of(matrix: dict, cell: dict) -> dict:
    mid = cell.get("media")
    if isinstance(mid, dict):
        return mid
    if mid and mid in matrix.get("media", {}):
        return dict(matrix["media"][mid])
    return {"name": "default", "pattern": "cbr", "rate_bps": 2_000_000}


def self_check(matrix_paths: list[Path]) -> int:
    ncells = 0
    for p in matrix_paths:
        m = load_matrix(p)
        arms = m["arms"]
        for cell in m["cells"]:
            ncells += 1
            if "id" not in cell or "topology" not in cell:
                raise SystemExit(f"{p}: cell missing id/topology: {cell}")
            for a in cell_arms(m, cell):
                if a not in arms:
                    raise SystemExit(f"{p}: cell {cell['id']} unknown arm {a}")
            media_of(m, cell)
        seeds = int(m["defaults"].get("seeds", 10))
        cap = int(m["defaults"].get("seed_cap", 30))
        if seeds < 1 or cap < seeds or cap > 30 and cap != int(m["defaults"].get("seed_cap", 30)):
            pass
        if cap > 30:
            raise SystemExit(f"{p}: seed_cap {cap} exceeds 30")
    print(f"run.py self-check: ok ({ncells} cells across {len(matrix_paths)} file(s))")
    return 0


def estimate(matrix: dict, seeds: int, duration_s: float, jobs: int = 1) -> dict:
    n = 0
    skipped_moq = 0
    for cell in matrix["cells"]:
        for arm in cell_arms(matrix, cell):
            if matrix["arms"][arm].get("kind") == "moq":
                skipped_moq += seeds
                continue
            flows = int(cell.get("flows") or cell.get("receivers") or 1)
            n += seeds
            # high-BDP 20 flows still counts as one trial wall-time
            _ = flows
    jobs = max(1, jobs)
    # setup ~3 s, teardown ~1 s per trial
    serial = n * (duration_s + 4.0)
    wall = serial / jobs
    return {
        "trials": n,
        "moq_stub_skipped": skipped_moq,
        "duration_s": duration_s,
        "seeds": seeds,
        "jobs": jobs,
        "serial_hours": serial / 3600.0,
        "wall_hours_if_parallel": wall / 3600.0,
    }


def maceio_now() -> datetime:
    try:
        from zoneinfo import ZoneInfo

        return datetime.now(ZoneInfo("America/Maceio"))
    except Exception:
        return datetime.now().astimezone()


def run_id() -> str:
    t = maceio_now()
    return t.strftime("%Y%m%dT%H%M%S") + t.strftime("%z")


def probe_host() -> dict:
    prepend_sbin()
    info: dict[str, Any] = {
        "uname": os.uname().release,
        "tc": which("tc"),
        "ip": which("ip"),
        "tcpdump": which("tcpdump"),
        "unshare": which("unshare"),
        "qdiscs": {},
        "tcp_cc": [],
        "moq_rs": bool(which("moq-relay") or which("moq_relay") or which("moq-pub")),
    }
    cc = Path("/proc/sys/net/ipv4/tcp_available_congestion_control")
    if cc.is_file():
        info["tcp_cc"] = cc.read_text().split()
    # Probe qdiscs inside a disposable unshare if we are not already root-netns
    qdisc_names = ["netem", "tbf", "fq_codel", "pie", "dualpi2"]
    script = r"""
import os, subprocess, tempfile, textwrap, sys
os.environ["PATH"] = "/sbin:/usr/sbin:" + os.environ.get("PATH","")
subprocess.run(["ip","link","set","lo","up"], check=False)
for q in sys.argv[1:]:
    extra = " rate 1mbit burst 8k latency 50ms" if q == "tbf" else ""
    extra = " delay 1ms" if q == "netem" else extra
    r = subprocess.run(["tc","qdisc","add","dev","lo","root","handle","1:",q] + extra.split(),
                       capture_output=True, text=True)
    ok = r.returncode == 0
    if ok:
        subprocess.run(["tc","qdisc","del","dev","lo","root"], capture_output=True)
    print(q, "yes" if ok else "no")
"""
    try:
        if os.environ.get(SANDBOX_ENV) == "1" or os.geteuid() == 0:
            proc = subprocess.run(
                [sys.executable, "-c", script, *qdisc_names],
                capture_output=True, text=True, check=False,
            )
        else:
            proc = subprocess.run(
                ["unshare", "--user", "--net", "--map-root-user", "--",
                 sys.executable, "-c", script, *qdisc_names],
                capture_output=True, text=True, check=False,
            )
        for line in proc.stdout.splitlines():
            parts = line.split()
            if len(parts) >= 2:
                info["qdiscs"][parts[0]] = parts[1] == "yes"
    except OSError:
        pass
    return info


def enter_sandbox(argv: list[str]) -> None:
    if os.environ.get(SANDBOX_ENV) == "1":
        prepare_run_mount()
        return
    prepend_sbin()
    if not which("unshare"):
        raise SystemExit("unshare is required for the netns testbed")
    env = os.environ.copy()
    env[SANDBOX_ENV] = "1"
    env["PATH"] = SBIN + ":" + env.get("PATH", "")
    cmd = [
        "unshare", "--user", "--net", "--map-root-user", "--mount",
        "--propagation", "private", "--", sys.executable, *argv,
    ]
    os.execvpe("unshare", cmd, env)


def prepare_run_mount() -> None:
    # Private tmpfs /run so `ip netns` can create /run/netns.
    run(["mount", "-t", "tmpfs", "tmpfs", "/run"])
    os.makedirs("/run/netns", exist_ok=True)
    os.makedirs("/run/lock", exist_ok=True)
    subprocess.run(["ip", "link", "set", "lo", "up"], check=False)


def netns_add(name: str) -> None:
    run(["ip", "netns", "add", name])
    run(["ip", "netns", "exec", name, "ip", "link", "set", "lo", "up"])


def netns_del(name: str) -> None:
    subprocess.run(["ip", "netns", "delete", name], check=False,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def veth(a_ns: str, a_if: str, a_ip: str, b_ns: str, b_if: str, b_ip: str | None) -> None:
    tmp_a, tmp_b = f"t{os.getpid()}a", f"t{os.getpid()}b"
    # names are unique enough in the current netns (the sandbox)
    run(["ip", "link", "add", a_if, "type", "veth", "peer", "name", b_if])
    run(["ip", "link", "set", a_if, "netns", a_ns])
    run(["ip", "link", "set", b_if, "netns", b_ns])
    run(["ip", "netns", "exec", a_ns, "ip", "addr", "add", a_ip, "dev", a_if])
    run(["ip", "netns", "exec", a_ns, "ip", "link", "set", a_if, "up"])
    if b_ip:
        run(["ip", "netns", "exec", b_ns, "ip", "addr", "add", b_ip, "dev", b_if])
    run(["ip", "netns", "exec", b_ns, "ip", "link", "set", b_if, "up"])
    _ = (tmp_a, tmp_b)


def ns_exec(ns: str, *cmd: str, background=False, **kw):
    full = ["ip", "netns", "exec", ns, *cmd]
    if background:
        return subprocess.Popen(full, **kw)
    return run(full, **kw)


def find_bins(build: Path) -> dict[str, Path]:
    names = {
        "relayd": ["gmtp-relayd"],
        "gmtp": ["gmtp-bench"],
        "tcp": ["tcp-bench"],
        "impair": ["gmtp-impair"],
    }
    out = {}
    search = [build, build / "relayd", REPO / "out" / "tests",
              REPO / "out" / "tests" / "relayd"]
    for key, cands in names.items():
        found = None
        for d in search:
            for n in cands:
                p = d / n
                if p.is_file() and os.access(p, os.X_OK):
                    found = p
                    break
            if found:
                break
        if not found:
            raise SystemExit(f"missing {cands[0]} (build the tests tree first)")
        out[key] = found
    return out


def ensure_build(build: Path) -> dict[str, Path]:
    try:
        return find_bins(build)
    except SystemExit:
        pass
    print(f"building harness tools in {build} ...", flush=True)
    run(["cmake", "-S", str(REPO / "tests"), "-B", str(build)])
    run(["cmake", "--build", str(build), "-j", str(os.cpu_count() or 2),
         "--target", "gmtp-bench", "--target", "tcp-bench",
         "--target", "gmtp-impair", "--target", "gmtp-relayd"])
    return find_bins(build)


def http_metrics(ns: str, port: int = METRICS_PORT) -> dict:
    # Fetch from inside the namespace via python, or curl if present.
    script = (
        "import urllib.request,sys;\n"
        f"print(urllib.request.urlopen('http://127.0.0.1:{port}/metrics.json'"
        ", timeout=2).read().decode())\n"
    )
    try:
        proc = ns_exec(ns, sys.executable, "-c", script, check=False,
                       capture_output=True, text=True)
        if proc.returncode == 0 and proc.stdout.strip():
            return json.loads(proc.stdout)
    except Exception:
        pass
    return {}


def cpu_sample(pid: int) -> tuple[float, float]:
    """Return (process_jiffies, wall_ns)."""
    try:
        parts = Path(f"/proc/{pid}/stat").read_text().split()
        # comm can contain spaces inside parentheses; utime=14, stime=15 in 1-based
        # After split on the last ")":
        rest = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[-1].split()
        utime = int(rest[11])
        stime = int(rest[12])
        return float(utime + stime), time.time()
    except (OSError, ValueError, IndexError):
        return 0.0, time.time()


def hz() -> float:
    try:
        return float(os.sysconf("SC_CLK_TCK"))
    except (ValueError, OSError):
        return 100.0


class Trial:
    def __init__(self, prefix: str, bins: dict[str, Path], out: Path):
        self.prefix = prefix
        self.bins = bins
        self.out = out
        self.nss: list[str] = []
        self.procs: list[subprocess.Popen] = []

    def add_ns(self, name: str) -> str:
        netns_add(name)
        self.nss.append(name)
        return name

    def close(self) -> None:
        for p in self.procs:
            if p.poll() is None:
                p.send_signal(signal.SIGTERM)
        t0 = time.time()
        for p in self.procs:
            try:
                p.wait(timeout=max(0.1, 3 - (time.time() - t0)))
            except subprocess.TimeoutExpired:
                p.kill()
        for n in self.nss:
            netns_del(n)

    def start(self, ns: str, *cmd, **kw) -> subprocess.Popen:
        log = kw.pop("log", None)
        if log:
            f = open(log, "ab")
            kw.setdefault("stdout", f)
            kw.setdefault("stderr", subprocess.STDOUT)
        p = ns_exec(ns, *cmd, background=True, **kw)
        self.procs.append(p)
        return p


def setup_relay_topo(tr: Trial, nrecv: int, access: dict | None) -> dict:
    """sender -- bottleneck -- relay -- clients. Returns addressing."""
    p = tr.prefix
    snd, btn, rly = tr.add_ns(f"{p}s"), tr.add_ns(f"{p}b"), tr.add_ns(f"{p}r")
    veth(snd, "s0", "10.10.0.1/24", btn, "b0", None)
    veth(rly, "r0", "10.10.0.2/24", btn, "b1", None)
    clients = []
    for i in range(nrecv):
        cli = tr.add_ns(f"{p}c{i}")
        rip, cip = f"10.20.{i}.1/24", f"10.20.{i}.10/24"
        # If access impairment is requested, insert a per-client impair ns.
        if access:
            acc = tr.add_ns(f"{p}a{i}")
            veth(rly, f"r{i+1}", rip, acc, "x0", None)
            veth(cli, "c0", cip, acc, "x1", None)
            clients.append({"ns": cli, "ip": f"10.20.{i}.10", "if": "c0",
                            "relay": f"10.20.{i}.1", "acc_ns": acc,
                            "acc_ifs": ("x0", "x1")})
        else:
            veth(rly, f"r{i+1}", rip, cli, "c0", cip)
            clients.append({"ns": cli, "ip": f"10.20.{i}.10", "if": "c0",
                            "relay": f"10.20.{i}.1"})
    return {
        "snd": snd, "btn": btn, "rly": rly, "clients": clients,
        "snd_ip": "10.10.0.1", "rly_trunk": "10.10.0.2",
        "btn_ifs": ("b0", "b1"),
    }


def start_impair(tr: Trial, ns: str, ifa: str, ifb: str, link: dict,
                 seed: int, duration: float, out: Path) -> subprocess.Popen:
    cmd = [
        str(tr.bins["impair"]),
        "--if-a", ifa, "--if-b", ifb,
        "--seed", str(seed),
        "--duration", str(duration + 8),
        "--buffer-ms", str(int(link.get("buffer_ms", 50))),
        "--aqm", str(link.get("aqm", "droptail")),
        "--out", str(out),
    ]
    if link.get("rate_bps"):
        cmd += ["--rate-bps", str(int(link["rate_bps"]))]
    if link.get("delay_ms"):
        cmd += ["--delay-ms", str(link["delay_ms"])]
    if link.get("loss_p"):
        cmd += ["--loss-p", str(link["loss_p"])]
    if link.get("ge"):
        ge = ",".join(str(x) for x in link["ge"])
        cmd += ["--ge", ge]
    if "ecn" in link:
        cmd += ["--ecn", str(int(link["ecn"]))]
    return tr.start(ns, *cmd, log=out.with_suffix(".log"))


def read_json(path: Path) -> dict:
    if not path.is_file():
        return {}
    try:
        return json.loads(path.read_text())
    except json.JSONDecodeError:
        return {"parse_error": str(path)}


def merge_recv(paths: list[Path]) -> dict:
    recs = [read_json(p) for p in paths if p.is_file()]
    if not recs:
        return {}
    if len(recs) == 1:
        return recs[0]
    # honest reporters first for headline metrics
    honest = [r for r in recs if r.get("reporter", "normal") == "normal"] or recs
    base = dict(honest[0])
    base["receivers"] = recs
    # mean stall / latency over honest receivers
    def mean(xs):
        xs = [x for x in xs if x is not None]
        return sum(xs) / len(xs) if xs else None

    for key in ("stall_200ms", "stall_1s"):
        base[key] = {
            "ratio": mean([(r.get(key) or {}).get("ratio") for r in honest]),
            "count": mean([(r.get(key) or {}).get("count") for r in honest]),
            "duration_s": mean([(r.get(key) or {}).get("duration_s") for r in honest]),
        }
    base["goodput_bps"] = mean([r.get("goodput_bps") for r in honest])
    base["loss_ratio"] = mean([r.get("loss_ratio") for r in honest])
    return base


def run_trial(cfg: dict) -> dict:
    """Run one (cell, arm, seed). cfg has resolved fields and paths."""
    tr = Trial(cfg["prefix"], cfg["bins"], cfg["outdir"])
    result = {
        "cell": cfg["cell_id"],
        "family": cfg["family"],
        "arm": cfg["arm_id"],
        "seed": cfg["seed"],
        "skipped": False,
    }
    try:
        arm = cfg["arm"]
        cell = cfg["cell"]
        media = cfg["media"]
        duration = cfg["duration"]
        nrecv = int(cell.get("receivers") or 1)
        if cell.get("flows") and cell.get("topology") != "relay":
            nrecv = max(nrecv, 1)
        if cell.get("topology") in ("binary_tree", "geant", "chain"):
            # Same single-relay data path; the extra hops are approximated
            # by stacking delay on the bottleneck (documented in README).
            nrecv = int(cell.get("flows") or cell.get("receivers") or nrecv)
        reporters = list(cell.get("reporters") or ["normal"] * nrecv)
        while len(reporters) < nrecv:
            reporters.append("normal")

        if arm.get("kind") == "moq":
            result["skipped"] = True
            result["skip_reason"] = "moq-rs is not pinned/runnable locally (see bench/ccid/moq.md)"
            return result
        if arm.get("kind") == "tcp" and arm.get("optional_kernel") == "bbr":
            if "bbr" not in cfg["host"].get("tcp_cc", []):
                result["skipped"] = True
                result["skip_reason"] = "kernel has no tcp_bbr (CONFIG_TCP_CONG_BBR is unset)"
                return result

        topo = setup_relay_topo(tr, nrecv if arm.get("kind") == "gmtp" else 1,
                                cell.get("access") if arm.get("kind") == "gmtp" else None)
        # Bottleneck impair (CRN: seed is the trial seed, shared across arms)
        imp_path = cfg["outdir"] / "impair.json"
        start_impair(tr, topo["btn"], topo["btn_ifs"][0], topo["btn_ifs"][1],
                     cell.get("bottleneck") or {}, cfg["seed"], duration, imp_path)
        # Optional access impair, also seeded (seed+1000+i) — not CRN across arms
        # for the access leg of heterogeneous cells only; bottleneck uses CRN.
        if arm.get("kind") == "gmtp":
            for i, cl in enumerate(topo["clients"]):
                if cell.get("access") and "acc_ns" in cl:
                    start_impair(
                        tr, cl["acc_ns"], cl["acc_ifs"][0], cl["acc_ifs"][1],
                        cell["access"], cfg["seed"] + 1000 + i, duration,
                        cfg["outdir"] / f"impair-acc{i}.json",
                    )

        relay_pid = None
        cpu0 = (0.0, 0.0)
        if arm.get("kind") == "gmtp":
            rlog = cfg["outdir"] / "relayd.log"
            # The relay negotiates the CCID on both legs (upstream to the
            # sender, downstream to the receivers). Its built-in default
            # prefers CCID-0 on both, so without this file every GMTP arm
            # silently ran CCID-0 (found 15 Dec 2026, #143).
            rconf = cfg["outdir"] / "relayd.conf"
            ccid_s = str(int(arm["ccid"]))
            ecn_s = {0: "off", 1: "classic", 2: "l4s"}[int(arm.get("ecn") or 0)]
            rconf.write_text(
                "listen 0.0.0.0:61230\n"
                f"metrics 127.0.0.1:{METRICS_PORT}\n"
                "log-level info\n"
                f"cc.up.prefer {ccid_s}\n"
                f"cc.down.prefer {ccid_s}\n"
                f"cc.ecn {ecn_s}\n"
            )
            rp = tr.start(
                topo["rly"], str(tr.bins["relayd"]),
                "--config", str(rconf),
                "--listen", "0.0.0.0:61230",
                "--metrics", f"127.0.0.1:{METRICS_PORT}",
                "--log-level", "info",
                log=rlog,
            )
            relay_pid = rp.pid
            time.sleep(0.2)
            cpu0 = cpu_sample(relay_pid)

        flowname = f"{cfg['seed']:08x}" + ("ab" * 12)
        recvs = []
        recv_paths = []
        rate = int(media.get("rate_bps") or 2_000_000)
        pattern = media.get("pattern") or "cbr"
        payload = int(cfg.get("payload") or 800)

        if arm.get("kind") == "gmtp":
            for i, cl in enumerate(topo["clients"]):
                outp = cfg["outdir"] / f"recv{i}.json"
                recv_paths.append(outp)
                cmd = [
                    str(tr.bins["gmtp"]), "recv", "--join",
                    "--host", cl["relay"], "--port", str(LAB_PORT),
                    "--bind", cl["ip"],
                    "--ccid", str(int(arm["ccid"])),
                    "--ecn", str(int(arm.get("ecn") or 0)),
                    "--duration", str(duration + 2),
                    "--rate-bps", str(rate),
                    "--pattern", pattern,
                    "--payload", str(payload),
                    "--flowname", flowname,
                    "--seed", str(cfg["seed"]),
                    "--reporter", reporters[i],
                    "--out", str(outp),
                ]
                if media.get("gop_s"):
                    cmd += ["--gop-s", str(media["gop_s"])]
                if media.get("key_mult"):
                    cmd += ["--key-mult", str(media["key_mult"])]
                recvs.append(tr.start(cl["ns"], *cmd, log=cfg["outdir"] / f"recv{i}.log"))
            time.sleep(0.4)
            send_out = cfg["outdir"] / "send.json"
            scmd = [
                str(tr.bins["gmtp"]), "send",
                "--host", topo["rly_trunk"], "--port", str(LAB_PORT),
                "--ccid", str(int(arm["ccid"])),
                "--ecn", str(int(arm.get("ecn") or 0)),
                "--duration", str(duration),
                "--rate-bps", str(rate),
                "--max-tx-bps", str(int(media.get("rate_bps", rate) * 4)),
                "--pattern", pattern,
                "--payload", str(payload),
                "--flowname", flowname,
                "--seed", str(cfg["seed"]),
                "--out", str(send_out),
            ]
            if media.get("gop_s"):
                scmd += ["--gop-s", str(media["gop_s"])]
            if media.get("key_mult"):
                scmd += ["--key-mult", str(media["key_mult"])]
            sp = tr.start(topo["snd"], *scmd, log=cfg["outdir"] / "send.log")
        else:
            # TCP reference arm: recv in the relay ns, send in snd, same bottleneck.
            send_out = cfg["outdir"] / "send.json"
            recv_out = cfg["outdir"] / "recv0.json"
            recv_paths.append(recv_out)
            recvs.append(tr.start(
                topo["rly"], str(tr.bins["tcp"]), "recv",
                "--bind", topo["rly_trunk"], "--port", "5201",
                "--cc", str(arm.get("cc") or "cubic"),
                "--duration", str(duration + 2),
                "--rate-bps", str(rate),
                "--pattern", pattern,
                "--payload", str(payload),
                "--out", str(recv_out),
                log=cfg["outdir"] / "recv0.log",
            ))
            time.sleep(0.3)
            sp = tr.start(
                topo["snd"], str(tr.bins["tcp"]), "send",
                "--host", topo["rly_trunk"], "--port", "5201",
                "--cc", str(arm.get("cc") or "cubic"),
                "--duration", str(duration),
                "--rate-bps", str(rate),
                "--pattern", pattern,
                "--payload", str(payload),
                "--out", str(send_out),
                log=cfg["outdir"] / "send.log",
            )

        # Optional competing TCP flow through the same bottleneck.
        compete = cell.get("compete")
        comp_out = None
        if compete and compete.get("kind") == "tcp":
            cc = compete.get("cc") or "cubic"
            if cc == "bbr" and "bbr" not in cfg["host"].get("tcp_cc", []):
                result["compete_skipped"] = "no tcp_bbr"
            else:
                crecv = cfg["outdir"] / "compete-recv.json"
                csend = cfg["outdir"] / "compete-send.json"
                tr.start(
                    topo["rly"], str(tr.bins["tcp"]), "recv",
                    "--bind", topo["rly_trunk"], "--port", "5202",
                    "--cc", cc,
                    "--duration", str(duration + 2),
                    "--rate-bps", str(int(compete.get("rate_bps") or 0)),
                    "--out", str(crecv),
                    log=cfg["outdir"] / "compete-recv.log",
                )
                time.sleep(0.2)
                tr.start(
                    topo["snd"], str(tr.bins["tcp"]), "send",
                    "--host", topo["rly_trunk"], "--port", "5202",
                    "--cc", cc,
                    "--duration", str(duration),
                    "--rate-bps", str(int(compete.get("rate_bps") or 0)),
                    "--out", str(csend),
                    log=cfg["outdir"] / "compete-send.log",
                )
                comp_out = (csend, crecv)

        # Wait for the primary sender, then a short drain.
        try:
            sp.wait(timeout=duration + 15)
        except subprocess.TimeoutExpired:
            sp.kill()
            result["sender_timeout"] = True
        time.sleep(0.6)

        recv = merge_recv(recv_paths)
        send = read_json(send_out)
        impair = read_json(imp_path)
        metrics = http_metrics(topo["rly"]) if arm.get("kind") == "gmtp" else {}
        result.update(recv)
        result["send"] = str(send_out)
        result["recv"] = str(recv_paths[0]) if recv_paths else None
        result["send_metrics"] = send
        result["impair"] = impair
        result["relay_metrics"] = metrics
        # negotiated ccid
        if "ccid_negotiated" not in result:
            result["ccid_negotiated"] = send.get("ccid_negotiated")
        result["ccid_requested"] = arm.get("ccid")
        # control overhead ≈ 1 - payload/wire
        wire = impair.get("bytes_out") or impair.get("bytes_in") or 0
        payload_b = recv.get("recv_bytes") or send.get("sent_bytes") or 0
        result["control_overhead"] = (
            (1.0 - (payload_b / wire)) if wire and payload_b else None
        )
        result["head_drop_rate"] = None
        if metrics:
            drops = metrics.get("gmtp_cc_events_total_queue_drop")
            result["head_drop_rate"] = drops
        if relay_pid:
            cpu1 = cpu_sample(relay_pid)
            dj = cpu1[0] - cpu0[0]
            dt = max(1e-6, cpu1[1] - cpu0[1])
            result["relay_cpu"] = {
                "jiffies": dj,
                "cpu_s": dj / hz(),
                "wall_s": dt,
                "cpu_pct": (dj / hz()) / dt * 100.0,
            }
            # collapse: process died early or zero honest goodput with live send
            if not Path(f"/proc/{relay_pid}").exists() and not result.get("skipped"):
                result["relay_collapse"] = True
        honest_gp = recv.get("goodput_bps") or 0
        if arm.get("kind") == "gmtp" and send.get("sent_packets", 1) > 0 and honest_gp <= 0:
            # Do not flag collapse on a 2 s smoke just because of handshake slowness
            if duration >= 10:
                result["relay_collapse"] = True
        # Jain vs competing TCP
        if comp_out:
            crecv = read_json(comp_out[1])
            gmtp_g = float(recv.get("goodput_bps") or 0)
            tcp_g = float(crecv.get("goodput_bps") or 0)
            j = None
            if gmtp_g > 0 or tcp_g > 0:
                s, s2 = gmtp_g + tcp_g, gmtp_g * gmtp_g + tcp_g * tcp_g
                j = (s * s) / (2 * s2) if s2 else None
            if (compete or {}).get("cc") == "cubic":
                result["jain_vs_cubic"] = j
            elif (compete or {}).get("cc") == "bbr":
                result["jain_vs_bbr"] = j
            result["compete_goodput_bps"] = tcp_g
        # Guard (#143, 15 Dec 2026): a GMTP arm whose CC leg never confirmed
        # the requested CCID ran CCID-0 behaviour. Such a trial must never
        # vote, so it is marked failed with an explicit reason instead of
        # being reported under the requested CCID's label.
        if arm.get("kind") == "gmtp" and not result.get("skipped"):
            req = int(arm.get("ccid") or 0)
            neg = result.get("ccid_negotiated")
            if req != 0 and neg != req:
                result["ccid_inactive"] = True
                result["error"] = (
                    f"CCID-{req} requested but CCID {neg} reported active "
                    "(CC leg never confirmed; see #143)"
                )
        # glass-to-glass is the one-way latency (same-host CLOCK_MONOTONIC)
        if recv.get("latency_us"):
            result["glass_to_glass_us"] = recv["latency_us"]
        if not recv and arm.get("kind") in ("gmtp", "tcp") and not result.get("skipped"):
            result["error"] = "receiver wrote no metrics (tool may have rejected arguments)"
        result["ok"] = (
            not result.get("sender_timeout")
            and not result.get("skipped")
            and not result.get("error")
            and bool(recv)
        )
        # persist the aggregate
        agg = cfg["outdir"] / "aggregate.json"
        agg.write_text(json.dumps(result, indent=2, default=str) + "\n")
        result["path"] = str(agg)
        return result
    except Exception as exc:
        result["ok"] = False
        result["error"] = f"{type(exc).__name__}: {exc}"
        (cfg["outdir"] / "error.txt").write_text(result["error"] + "\n")
        return result
    finally:
        tr.close()


def write_csv(path: Path, rows: list[dict]) -> None:
    fields = [
        "cell", "family", "arm", "seed", "skipped", "skip_reason", "ok",
        "goodput_bps", "loss_ratio", "startup_s",
        "stall_200ms_ratio", "stall_200ms_count",
        "stall_1s_ratio", "stall_1s_count",
        "latency_p50_us", "latency_p95_us", "latency_p99_us",
        "media_rate_attainment", "floor_hits", "rate_cov",
        "jain_vs_cubic", "jain_vs_bbr", "control_overhead",
        "relay_cpu_pct", "head_drop_rate", "relay_collapse",
        "ccid_negotiated", "error",
    ]
    with path.open("w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=fields, extrasaction="ignore")
        w.writeheader()
        for r in rows:
            row = {
                "cell": r.get("cell"),
                "family": r.get("family"),
                "arm": r.get("arm"),
                "seed": r.get("seed"),
                "skipped": r.get("skipped"),
                "skip_reason": r.get("skip_reason"),
                "ok": r.get("ok"),
                "goodput_bps": r.get("goodput_bps"),
                "loss_ratio": r.get("loss_ratio"),
                "startup_s": r.get("startup_s"),
                "stall_200ms_ratio": (r.get("stall_200ms") or {}).get("ratio"),
                "stall_200ms_count": (r.get("stall_200ms") or {}).get("count"),
                "stall_1s_ratio": (r.get("stall_1s") or {}).get("ratio"),
                "stall_1s_count": (r.get("stall_1s") or {}).get("count"),
                "latency_p50_us": (r.get("latency_us") or {}).get("p50"),
                "latency_p95_us": (r.get("latency_us") or {}).get("p95"),
                "latency_p99_us": (r.get("latency_us") or {}).get("p99"),
                "media_rate_attainment": r.get("media_rate_attainment"),
                "floor_hits": r.get("floor_hits"),
                "rate_cov": r.get("rate_cov"),
                "jain_vs_cubic": r.get("jain_vs_cubic"),
                "jain_vs_bbr": r.get("jain_vs_bbr"),
                "control_overhead": r.get("control_overhead"),
                "relay_cpu_pct": (r.get("relay_cpu") or {}).get("cpu_pct"),
                "head_drop_rate": r.get("head_drop_rate"),
                "relay_collapse": r.get("relay_collapse"),
                "ccid_negotiated": r.get("ccid_negotiated"),
                "error": r.get("error"),
            }
            w.writerow(row)


def main(argv: list[str] | None = None) -> int:
    argv = list(sys.argv[1:] if argv is None else argv)
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--matrix", type=Path, default=None)
    ap.add_argument("--smoke", action="store_true", help="tiny 1-seed / 3-cell run")
    ap.add_argument("--seeds", type=int, default=None)
    ap.add_argument("--duration", type=float, default=None, help="seconds per trial")
    ap.add_argument("--cells", default=None, help="comma-separated cell ids")
    ap.add_argument("--arms", default=None, help="comma-separated arm ids")
    ap.add_argument("--out", type=Path, default=None)
    ap.add_argument("--build", type=Path, default=REPO / "out" / "tests")
    ap.add_argument("--jobs", type=int, default=1, help="reserved; trials run serially today")
    ap.add_argument("--no-sandbox", action="store_true")
    ap.add_argument("--estimate", action="store_true")
    ap.add_argument("--self-check", action="store_true")
    ap.add_argument("--skip-analyze", action="store_true")
    args = ap.parse_args(argv)

    prepend_sbin()
    if args.self_check:
        return self_check([DEFAULT_MATRIX, SMOKE_MATRIX])

    matrix_path = args.matrix or (SMOKE_MATRIX if args.smoke else DEFAULT_MATRIX)
    matrix = load_matrix(matrix_path)
    defaults = matrix["defaults"]
    seeds = args.seeds if args.seeds is not None else int(defaults.get("seeds", 10))
    cap = int(defaults.get("seed_cap", 30))
    if seeds > cap:
        raise SystemExit(f"--seeds {seeds} exceeds cap {cap}")
    if seeds < 1:
        raise SystemExit("--seeds must be >= 1")
    duration = args.duration if args.duration is not None else float(defaults.get("duration_s", 30))
    want_cells = set(args.cells.split(",")) if args.cells else None
    want_arms = set(args.arms.split(",")) if args.arms else None
    cells = [c for c in matrix["cells"] if not want_cells or c["id"] in want_cells]
    if want_cells and len(cells) != len(want_cells):
        missing = want_cells - {c["id"] for c in cells}
        raise SystemExit(f"unknown cells: {sorted(missing)}")

    if args.estimate:
        sub = dict(matrix)
        sub["cells"] = cells
        est = estimate(sub, seeds, duration, jobs=max(1, args.jobs))
        print(json.dumps(est, indent=2))
        hours = est["serial_hours"]
        print(
            f"\nFull serial wall-clock estimate: {hours:.1f} h "
            f"({est['trials']} trials × {duration:.0f}s plus ~4s setup each) "
            f"on this box. MoQ stub trials are not counted."
        )
        return 0

    # Build on the host before unshare (compilers, cmake caches).
    if os.environ.get(SANDBOX_ENV) != "1":
        bins = ensure_build(args.build)
        host = probe_host()
        if not args.no_sandbox:
            # Re-exec into the sandbox; the child skips the build if bins exist.
            enter_sandbox(sys.argv)
            # not reached
        else:
            bins = ensure_build(args.build)
    else:
        prepare_run_mount()
        bins = ensure_build(args.build)
        host = probe_host()

    art_root = args.out or Path(defaults.get("artifacts_root") or DEFAULT_ART)
    rid = os.environ.get("GMTP_CCID_BENCH_RUN_ID") or run_id()
    os.environ["GMTP_CCID_BENCH_RUN_ID"] = rid
    outdir = art_root / rid
    outdir.mkdir(parents=True, exist_ok=True)
    # also drop an index pointer in the repo-local folder (not committed)
    local = REPO / "bench" / "ccid" / "out" / rid
    try:
        local.mkdir(parents=True, exist_ok=True)
    except OSError:
        local = None

    print(f"run-id {rid}", flush=True)
    print(f"artefacts {outdir}", flush=True)
    print(f"host qdiscs={host.get('qdiscs')} tcp_cc={host.get('tcp_cc')}", flush=True)

    rows = []
    n_ok = n_skip = n_fail = 0
    for cell in cells:
        arms = [a for a in cell_arms(matrix, cell) if not want_arms or a in want_arms]
        for seed in range(seeds):
            for arm_id in arms:
                trial_dir = outdir / cell["id"] / arm_id / f"seed{seed}"
                trial_dir.mkdir(parents=True, exist_ok=True)
                prefix = f"g{os.getpid()}{len(rows)%97}"
                cfg = {
                    "prefix": prefix,
                    "bins": bins,
                    "outdir": trial_dir,
                    "cell": cell,
                    "cell_id": cell["id"],
                    "family": cell.get("family") or cell["id"],
                    "arm_id": arm_id,
                    "arm": matrix["arms"][arm_id],
                    "seed": seed,
                    "duration": duration,
                    "media": media_of(matrix, cell),
                    "payload": defaults.get("payload", 800),
                    "host": host,
                }
                print(f"  {cell['id']} {arm_id} seed={seed} ...", flush=True)
                rec = run_trial(cfg)
                rows.append(rec)
                if rec.get("skipped"):
                    n_skip += 1
                    print(f"    skip: {rec.get('skip_reason')}", flush=True)
                elif rec.get("ok"):
                    n_ok += 1
                    gp = rec.get("goodput_bps")
                    print(f"    ok goodput={gp}", flush=True)
                else:
                    n_fail += 1
                    print(f"    FAIL {rec.get('error') or rec}", flush=True)

    index = {
        "schema": "gmtp-ccid-bench-index-v1",
        "run_id": rid,
        "started_local": maceio_now().isoformat(),
        "timezone": "America/Maceio",
        "matrix": str(matrix_path),
        "seeds": seeds,
        "duration_s": duration,
        "host": host,
        "bins": {k: str(v) for k, v in bins.items()},
        "n_ok": n_ok,
        "n_skip": n_skip,
        "n_fail": n_fail,
        "runs": rows,
    }
    (outdir / "index.json").write_text(json.dumps(index, indent=2, default=str) + "\n")
    write_csv(outdir / "results.csv", rows)
    # directory listing / pointer
    (art_root / "INDEX.md").write_text(
        f"# CCID bench artefacts\n\nLatest: `{rid}` → `{outdir}`\n"
        f"(times in America/Maceio)\n"
    )
    if local:
        (local / "WHERE.txt").write_text(str(outdir) + "\n")

    if not args.skip_analyze:
        an = Path(__file__).with_name("analyze.py")
        subprocess.run([sys.executable, str(an), "--index", str(outdir / "index.json"),
                        "--out-dir", str(outdir)], check=False)

    print(f"done: ok={n_ok} skip={n_skip} fail={n_fail} out={outdir}")
    # Smoke / harness success: at least one non-skipped ok trial, zero crashes of the runner.
    # Individual arm failures are recorded; a total whitewash is a harness bug.
    if n_ok == 0 and n_skip == len(rows):
        return 1
    return 0 if n_fail == 0 or n_ok > 0 else 1


if __name__ == "__main__":
    sys.exit(main())
