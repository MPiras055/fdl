#!/usr/bin/env python3
"""Local benchmarks for fdl-cli: wall time, CPU time and peak memory per scenario.

Usage: bench.py PATH_TO_FDL_CLI [--out DIR] [--runs N] [scenario ...]

The sources are served by tests/support/server.py from a temporary folder; downloads go to --out
(default: a temporary folder; use one on a real disk to see disk effects). Scenarios:

  big        one 512 MiB file, 16 connections, unthrottled
  limited    the same file at a 100 MiB/s speed limit (wake-up overhead)
  small-hls  HLS: 3000 fragments of ~64 KiB (per-fragment overhead)
  aes-hls    HLS: 120 AES-128 fragments of 4 MiB (decryption, memory)
  tail-hls   HLS: 12 fragments of 8 MiB, server limited to 1 MiB/s per connection,
             8 connections (the slow tail when few big fragments remain)
"""
import argparse
import os
import shutil
import statistics
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
MiB = 1024 * 1024


class Server:
    def __init__(self, root, *args):
        self.p = subprocess.Popen([sys.executable, "-I", os.path.join(HERE, "..", "support", "server.py"), root, *args],
                                  stdout=subprocess.PIPE, text=True)
        self.port = int(self.p.stdout.readline())

    def url(self, name):
        return f"http://127.0.0.1:{self.port}/{name}"

    def close(self):
        self.p.terminate()
        self.p.wait()
        self.p.stdout.close()


def write(path, data):
    with open(path, "wb") as f:
        f.write(data)


def playlist(path, entries, key_line=""):
    body = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n" + key_line + "".join(f"#EXTINF:4.0,\n{e}\n" for e in entries)
    write(path, (body + "#EXT-X-ENDLIST\n").encode())


def make_fixtures(src, wanted):
    if "big" in wanted or "limited" in wanted:
        with open(os.path.join(src, "big.bin"), "wb") as f:
            for _ in range(512):
                f.write(os.urandom(MiB))
    if "small-hls" in wanted:
        names = []
        for i in range(3000):
            write(os.path.join(src, f"s{i}.ts"), os.urandom(64 * 1024 + (i * 37) % 4096))
            names.append(f"s{i}.ts")
        playlist(os.path.join(src, "small.m3u8"), names)
    if "aes-hls" in wanted:
        key = os.urandom(16)
        write(os.path.join(src, "key.bin"), key)
        names = []
        for i in range(120):
            enc = subprocess.run(["openssl", "enc", "-aes-128-cbc", "-K", key.hex(), "-iv", f"{i:032x}"],
                                 input=os.urandom(4 * MiB), capture_output=True, check=True).stdout
            write(os.path.join(src, f"a{i}.ts"), enc)
            names.append(f"a{i}.ts")
        playlist(os.path.join(src, "aes.m3u8"), names, '#EXT-X-KEY:METHOD=AES-128,URI="key.bin"\n')
    if "tail-hls" in wanted:
        names = []
        for i in range(12):
            write(os.path.join(src, f"t{i}.ts"), os.urandom(8 * MiB))
            names.append(f"t{i}.ts")
        playlist(os.path.join(src, "tail.m3u8"), names)


SCENARIOS = {
    # name: (server args, fdl-cli args, file)
    "big": ([], ["-n", "16"], "big.bin"),
    "limited": ([], ["-n", "16", "-l", "100m"], "big.bin"),
    "small-hls": ([], ["-n", "16"], "small.m3u8"),
    "aes-hls": ([], ["-n", "16"], "aes.m3u8"),
    "tail-hls": (["--rate", str(MiB)], ["-n", "8", "--fixed"], "tail.m3u8"),
}


def run_once(cli, out, server, cli_args, name):
    target = os.path.join(out, "out-" + name.replace(".m3u8", ".ts"))
    t = subprocess.run(["/usr/bin/time", "-f", "%e %U %S %M", cli, "-q", *cli_args, "-o", target, server.url(name)],
                       capture_output=True, text=True)
    if t.returncode != 0:
        raise RuntimeError(f"fdl-cli failed: {t.stderr.strip()}")
    wall, user, sys_, rss = t.stderr.strip().splitlines()[-1].split()
    os.remove(target)
    return float(wall), float(user) + float(sys_), int(rss) / 1024


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cli")
    ap.add_argument("--out", help="download folder (default: temporary)")
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("scenarios", nargs="*", default=list(SCENARIOS))
    a = ap.parse_args()
    unknown = set(a.scenarios) - set(SCENARIOS)
    if unknown:
        ap.error(f"unknown scenario(s): {', '.join(sorted(unknown))}")

    tmp = tempfile.mkdtemp(prefix="fdl-bench-")
    try:
        src = os.path.join(tmp, "src")
        os.mkdir(src)
        out = a.out or os.path.join(tmp, "out")
        os.makedirs(out, exist_ok=True)
        make_fixtures(src, set(a.scenarios))
        env_cfg = os.path.join(tmp, "cfg")  # keep remembered host data out of the user's config
        os.environ["XDG_CONFIG_HOME"] = env_cfg
        print(f"{'scenario':10s} {'wall s':>8s} {'cpu s':>8s} {'peak MiB':>9s}   (median of {a.runs})")
        for name in a.scenarios:
            server_args, cli_args, file = SCENARIOS[name]
            s = Server(src, *server_args)
            try:
                runs = [run_once(a.cli, out, s, cli_args, file) for _ in range(a.runs)]
            finally:
                s.close()
            med = [statistics.median(r[i] for r in runs) for i in range(3)]
            print(f"{name:10s} {med[0]:8.2f} {med[1]:8.2f} {med[2]:9.1f}", flush=True)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
