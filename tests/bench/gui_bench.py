#!/usr/bin/env python3
"""CPU, memory and threads of the real fdl-gui (offscreen), idle and while downloading.

Usage: gui_bench.py BUILD_DIR [--files N] [--mb SIZE]

Starts a throw-away fdl-gui (own config dir, own IPC name, so a running instance is left
alone), serves a sparse file from tests/support/server.py, adds N downloads through
fdl-host and reports the GUI process's CPU (whole and per thread), RSS and thread count.
Everything it creates lives in one temporary folder that is removed at the end.
"""
import argparse
import json
import os
import shutil
import sqlite3
import struct
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
HZ = os.sysconf("SC_CLK_TCK")


def cpu(path):
    f = open(path).read().rsplit(")", 1)[1].split()
    return (int(f[11]) + int(f[12])) / HZ


def rss_mib(pid):
    for line in open(f"/proc/{pid}/status"):
        if line.startswith("VmRSS"):
            return int(line.split()[1]) / 1024


def per_thread(pid):
    out = {}
    for t in os.listdir(f"/proc/{pid}/task"):
        try:
            name = open(f"/proc/{pid}/task/{t}/comm").read().strip()
            out[t] = (name, cpu(f"/proc/{pid}/task/{t}/stat"))
        except OSError:
            pass
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("build")
    ap.add_argument("--files", type=int, default=3)
    ap.add_argument("--mb", type=int, default=512)
    args = ap.parse_args()
    build = os.path.abspath(args.build)
    tmp = tempfile.mkdtemp(prefix="fdl-guibench-")
    server = gui = None
    try:
        src, out, cfg = (os.path.join(tmp, d) for d in ("src", "out", "cfg"))
        for d in (src, out, os.path.join(cfg, "fdl")):
            os.makedirs(d)
        with open(os.path.join(src, "big.bin"), "wb") as f:
            f.truncate(args.mb * 1024 * 1024)
        server = subprocess.Popen([sys.executable, "-I", os.path.join(HERE, "..", "support", "server.py"), src],
                                  stdout=subprocess.PIPE, text=True)
        port = int(server.stdout.readline())
        with sqlite3.connect(os.path.join(cfg, "fdl", "fdl.db")) as c:
            c.execute("create table settings(key TEXT PRIMARY KEY, value TEXT NOT NULL)")
            c.execute("insert into settings values('settings', ?)",
                      (json.dumps({"downloadDir": out, "monitorClipboard": False, "connections": 8}),))
        env = dict(os.environ, XDG_CONFIG_HOME=cfg, XDG_CACHE_HOME=os.path.join(tmp, "cache"), USER="fdl-guibench",
                   QT_QPA_PLATFORM="offscreen")
        gui = subprocess.Popen([os.path.join(build, "gui", "fdl-gui")], env=env, stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL)
        time.sleep(5)

        def native(msg):
            p = subprocess.Popen([os.path.join(build, "host", "fdl-host")], stdin=subprocess.PIPE,
                                 stdout=subprocess.PIPE, env=env)
            b = json.dumps(msg).encode()
            p.stdin.write(struct.pack("=I", len(b)) + b)
            p.stdin.flush()
            n = struct.unpack("=I", p.stdout.read(4))[0]
            r = json.loads(p.stdout.read(n))
            p.stdin.close()
            p.wait()
            return r

        c0 = cpu(f"/proc/{gui.pid}/stat")
        time.sleep(8)
        print(f"idle        : {(cpu(f'/proc/{gui.pid}/stat') - c0) / 8 * 100:5.1f} % of a core   rss {rss_mib(gui.pid):4.0f} MiB"
              f"   {len(os.listdir(f'/proc/{gui.pid}/task'))} threads")
        for i in range(args.files):
            r = native({"type": "add", "url": f"http://127.0.0.1:{port}/big.bin", "fileName": f"big{i}.bin", "silent": True})
            assert r.get("ok"), r
        time.sleep(1.5)
        a, c0, t0 = per_thread(gui.pid), cpu(f"/proc/{gui.pid}/stat"), time.time()
        time.sleep(4)
        b, dt = per_thread(gui.pid), time.time() - t0
        total = (cpu(f"/proc/{gui.pid}/stat") - c0) / dt * 100
        top = sorted(((round((b[t][1] - a.get(t, (0, 0))[1]) / dt * 100), b[t][0]) for t in b), reverse=True)[:4]
        print(f"downloading : {total:5.1f} % of a core   rss {rss_mib(gui.pid):4.0f} MiB   "
              f"{len(os.listdir(f'/proc/{gui.pid}/task'))} threads   busiest: {top}")
    finally:
        if gui:
            gui.terminate()
            gui.wait()
        if server:
            server.terminate()
            server.wait()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
