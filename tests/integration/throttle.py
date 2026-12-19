#!/usr/bin/env python3
"""Servers that throttle the way CDNs do (see docs/THROTTLING.md), for HLS and for plain files:
the bytes must be identical, and fdl must get around the limit by how it asks:

  burst   each connection's first 1 MiB is fast, after that 256 KiB/s: a connection that has
          decayed is replaced by a fresh one (which gets a new burst)
  flat    every connection 512 KiB/s from the start: nothing to gain, nothing may break
          (no needless reconnecting: the time must match what the connections allow)
  file-*  the same two servers for one 24 MiB file split over 4 connections

Usage: hls_throttle.py PATH_TO_FDL_CLI
"""
import os, shutil, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
MiB = 1 << 20
cli = sys.argv[1]
tmp = tempfile.mkdtemp(prefix="fdl-throttle-")
failures = []


def fixture(name, count, size, hls=True):
    d = os.path.join(tmp, name)
    os.makedirs(d)
    plain, lines = [], ["#EXTM3U", "#EXT-X-TARGETDURATION:4"]
    if not hls:
        data = os.urandom(size)
        open(os.path.join(d, "f.bin"), "wb").write(data)
        return d, data
    for i in range(count):
        data = os.urandom(size)
        plain.append(data)
        open(os.path.join(d, f"f{i}.ts"), "wb").write(data)
        lines += ["#EXTINF:4.0,", f"f{i}.ts"]
    open(os.path.join(d, "m.m3u8"), "w").write("\n".join(lines + ["#EXT-X-ENDLIST", ""]))
    return d, b"".join(plain)


def run(name, count, size, server_args, conns, limit, hls=True):
    d, expected = fixture(name, count, size, hls)
    sv = subprocess.Popen([sys.executable, "-I", os.path.join(HERE, "..", "support", "server.py"), d, *server_args],
                          stdout=subprocess.PIPE, text=True)
    port = int(sv.stdout.readline())
    out = os.path.join(tmp, name + ".out")
    env = dict(os.environ, XDG_CONFIG_HOME=os.path.join(tmp, "cfg"))
    t0 = time.time()
    try:
        r = subprocess.run([cli, "-q", "-n", str(conns), "--fixed", "-o", out, f"http://127.0.0.1:{port}/" + ("m.m3u8" if hls else "f.bin")],
                           env=env, capture_output=True, text=True, timeout=300)
    finally:
        sv.terminate()
    wall = time.time() - t0
    same = os.path.exists(out) and open(out, "rb").read() == expected
    print(f"{name:7s} {wall:6.1f}s  {'identical' if same else 'DIFFERENT'}  (limit {limit}s)")
    if r.returncode != 0 or not same:
        failures.append(f"{name}: exit {r.returncode}, identical={same} {r.stderr.strip()[-200:]}")
    elif wall > limit:
        failures.append(f"{name}: took {wall:.1f}s, expected under {limit}s")


run("burst", 16, 2 * MiB, ["--rate", str(256 * 1024), "--burst", str(MiB)], 4, 20)  # 28 s without replacing slow connections
run("flat", 12, 2 * MiB, ["--rate", str(512 * 1024)], 4, 14)                         # 12 s is what the connections allow
run("file-burst", 1, 24 * MiB, ["--rate", str(256 * 1024), "--burst", str(2 * MiB)], 4, 10, hls=False)  # 16 s without
run("file-flat", 1, 12 * MiB, ["--rate", str(512 * 1024)], 4, 8, hls=False)          # 6 s
shutil.rmtree(tmp, ignore_errors=True)
if failures:
    print("FAIL:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("OK")
