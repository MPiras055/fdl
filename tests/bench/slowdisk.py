#!/usr/bin/env python3
"""Slow-disk isolation benchmark: does a download to a slow disk hold up one to a fast disk?

Usage: slowdisk.py PATH_TO_FDL_CLI [--runs N]

Downloads fast.bin and slow.bin (128 MiB each) together with one fdl-cli. Writes to files
whose name contains "slow" are throttled to 10 MB/s by an LD_PRELOAD shim
(tests/bench/slowio.c, compiled on the fly with cc). Prints when each one finished.
Linux only. Expected: fast.bin finishes in well under a second, slow.bin in ~13 s.
"""
import argparse, os, shutil, statistics, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cli")
    ap.add_argument("--runs", type=int, default=3)
    a = ap.parse_args()
    tmp = tempfile.mkdtemp(prefix="fdl-slowdisk-")
    try:
        shim = os.path.join(tmp, "slowio.so")
        subprocess.run(["cc", "-O2", "-shared", "-fPIC", "-o", shim, os.path.join(HERE, "slowio.c"), "-ldl"],
                       check=True)
        src = os.path.join(tmp, "src")
        os.mkdir(src)
        for n in ("fast.bin", "slow.bin"):
            with open(os.path.join(src, n), "wb") as f:
                f.write(os.urandom(128 << 20))
        srv = subprocess.Popen([sys.executable, "-I", os.path.join(HERE, "..", "support", "server.py"), src],
                               stdout=subprocess.PIPE, text=True)
        port = int(srv.stdout.readline())
        env = dict(os.environ, LD_PRELOAD=shim)
        done = {"fast.bin": [], "slow.bin": []}
        try:
            for run in range(a.runs):
                out = os.path.join(tmp, f"out{run}")
                os.mkdir(out)
                t0 = time.monotonic()
                p = subprocess.Popen([a.cli, "-q", "-n", "8", "-d", out, f"http://127.0.0.1:{port}/fast.bin",
                                      f"http://127.0.0.1:{port}/slow.bin"], stdout=subprocess.PIPE, text=True, env=env)
                for line in p.stdout:
                    done[os.path.basename(line.strip())].append(time.monotonic() - t0)
                p.wait()
                shutil.rmtree(out)
        finally:
            srv.terminate()
            srv.wait()
        for name, t in done.items():
            print(f"{name}: done after {statistics.median(t):.2f} s (median of {len(t)})")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
