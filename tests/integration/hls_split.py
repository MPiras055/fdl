#!/usr/bin/env python3
"""HLS tail splitting: the last big fragments are fetched by two connections each (a Range
request for the second half), so they don't leave connections idle at the end.

Checks, against a server that limits each connection's speed:
  plain     12 x 4 MiB at 1 MiB/s per connection, 8 connections: identical bytes, and faster than
            the 8 s that one-connection-per-fragment needs (6 s is ideal with splitting)
  aes       the same with AES-128 (the halves are joined before decrypting): identical bytes
  no-range  a server that ignores Range: identical bytes, nothing hangs
  flaky     every 4th request answered 503 (helpers included): identical bytes

Usage: hls_split.py PATH_TO_FDL_CLI
"""
import os, shutil, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
MiB = 1 << 20
cli = sys.argv[1]
tmp = tempfile.mkdtemp(prefix="fdl-split-")
failures = []


def fixture(name, count, size, aes=False):
    d = os.path.join(tmp, name)
    os.makedirs(d)
    key = os.urandom(16)
    plain = []
    lines = ["#EXTM3U", "#EXT-X-TARGETDURATION:4"]
    if aes:
        open(os.path.join(d, "key.bin"), "wb").write(key)
        lines.append('#EXT-X-KEY:METHOD=AES-128,URI="key.bin"')
    for i in range(count):
        data = os.urandom(size)
        plain.append(data)
        out = data
        if aes:
            out = subprocess.run(["openssl", "enc", "-aes-128-cbc", "-K", key.hex(), "-iv", f"{i:032x}"],
                                 input=data, capture_output=True, check=True).stdout
        open(os.path.join(d, f"f{i}.ts"), "wb").write(out)
        lines += ["#EXTINF:4.0,", f"f{i}.ts"]
    open(os.path.join(d, "m.m3u8"), "w").write("\n".join(lines + ["#EXT-X-ENDLIST", ""]))
    return d, b"".join(plain)


def run(name, count, size, server_args, conns=8, aes=False, limit=None):
    d, expected = fixture(name, count, size, aes)
    sv = subprocess.Popen([sys.executable, "-I", os.path.join(HERE, "..", "support", "server.py"), d, *server_args],
                          stdout=subprocess.PIPE, text=True)
    port = int(sv.stdout.readline())
    out = os.path.join(tmp, name + ".out")
    env = dict(os.environ, XDG_CONFIG_HOME=os.path.join(tmp, "cfg"))
    t0 = time.time()
    try:
        r = subprocess.run([cli, "-q", "-n", str(conns), "--fixed", "-o", out, f"http://127.0.0.1:{port}/m.m3u8"],
                           env=env, capture_output=True, text=True, timeout=120)
    finally:
        sv.terminate()
    wall = time.time() - t0
    same = os.path.exists(out) and open(out, "rb").read() == expected
    print(f"{name:9s} {wall:5.1f}s  {'identical' if same else 'DIFFERENT'}")
    if r.returncode != 0 or not same:
        failures.append(f"{name}: exit {r.returncode}, identical={same} {r.stderr.strip()[-200:]}")
    elif limit and wall > limit:
        failures.append(f"{name}: took {wall:.1f}s, expected under {limit}s (the tail was not split)")


run("plain", 12, 4 * MiB, ["--rate", str(MiB)], limit=7.3)
run("aes", 10, 3 * MiB, ["--rate", str(2 * MiB)], aes=True)
run("no-range", 10, 3 * MiB, ["--rate", str(2 * MiB), "--no-range"])
run("flaky", 10, 3 * MiB, ["--rate", str(2 * MiB), "--flaky", "4"])
shutil.rmtree(tmp, ignore_errors=True)
if failures:
    print("FAIL:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("OK")
