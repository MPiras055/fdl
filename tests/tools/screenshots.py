#!/usr/bin/env python3
"""Developer tool: an isolated daemon with a made-up download list (done, failed, paused,
queued and two live downloads from a slow local server), then `fdl-gui --screenshot` in
the dark and light themes. Look at the PNGs to review a UI change.

Usage: screenshots.py BUILD_DIR OUT_DIR [theme ...]     (themes: dark light; default both)
"""
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
USER = "fdl-shots"


class Conn:
    def __init__(self):
        self.s = socket.socket(socket.AF_UNIX)
        for _ in range(100):
            try:
                self.s.connect(os.path.join(tempfile.gettempdir(), "fdl-daemon-" + USER))
                break
            except OSError:
                time.sleep(0.1)
        self.f = self.s.makefile("r")

    def call(self, msg):
        self.s.sendall(json.dumps(msg).encode() + b"\n")
        return json.loads(self.f.readline())


def main():
    build, out = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
    themes = sys.argv[3:] or ["dark", "light"]
    os.makedirs(out, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="fdl-shots-")
    procs = []
    try:
        src, dl, cfg = (os.path.join(tmp, d) for d in ("src", "dl", "cfg"))
        for d in (src, dl, os.path.join(cfg, "fdl")):
            os.makedirs(d)
        names = {"small": ["ubuntu-24.04.1-desktop-amd64.iso", "Q3-financial-report.pdf", "node-v22.msi", "photos-2026-summer.zip"],
                 "big": ["fedora-workstation-live.iso", "Cosmos-Laundromat-4K.mkv"]}
        for n in names["small"]:
            with open(os.path.join(src, n), "wb") as f:
                f.write(os.urandom(300_000))
        for n in names["big"]:
            with open(os.path.join(src, n), "wb") as f:
                f.truncate(900 << 20)  # sparse; the server reads zeros
        server = subprocess.Popen([sys.executable, "-I", os.path.join(HERE, "..", "support", "server.py"), src,
                                   "--rate", "250000"], stdout=subprocess.PIPE, text=True)
        procs.append(server)
        base = f"http://127.0.0.1:{int(server.stdout.readline())}/"
        env = dict(os.environ, XDG_CONFIG_HOME=cfg, USER=USER, QT_QPA_PLATFORM="offscreen",
                   FDL_DAEMON=os.path.join(build, "daemon", "fdl-daemon"), FDL_GUI="/bin/true")
        procs.append(subprocess.Popen([env["FDL_DAEMON"]], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL))
        os.environ.update(env)
        c = Conn()
        settings = {"downloadDir": dl, "monitorClipboard": False, "connections": 16, "maxConcurrent": 3, "smartDownloads": True}
        c.call({"type": "settings", "settings": settings, "rid": 1})
        time.sleep(0.3)

        def confirmed(url, name, start=True):
            c.call({"type": "addConfirmed", "request": {"url": base + url, "fileName": name, "dir": dl}, "startNow": start, "rid": 2})

        for n in names["small"][:3]:
            confirmed(n + ("?token=" + "x" * 700 if n.endswith(".msi") else ""), n)  # one with a long signed URL
        time.sleep(4)  # these finish
        c.call({"type": "add", "url": base + "missing/Interstellar-Soundscapes.flac", "silent": True, "rid": 3})
        confirmed(names["small"][3], names["small"][3], start=False)
        for n in names["big"]:
            confirmed(n, n)
        confirmed("missing/queued-one.bin", "wallpapers-4k-pack.7z")
        time.sleep(6)  # the live ones get going
        for theme in themes:
            c.call({"type": "settings", "settings": dict(settings, theme=theme), "rid": 4})
            r = subprocess.run([os.path.join(build, "gui", "fdl-gui"), "--screenshot", os.path.join(out, theme)],
                               env=env, capture_output=True, timeout=60)
            print(theme, "exit", r.returncode, r.stderr.decode()[-600:])
        c.call({"type": "quit", "rid": 5})
    finally:
        for p in procs:
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    p.kill()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
