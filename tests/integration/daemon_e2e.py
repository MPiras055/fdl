#!/usr/bin/env python3
"""The daemon and its clients: a fake window (this script) subscribes to fdl-daemon over the
local socket, receives the questions a browser click raises, answers them, and watches the
download list change. Also: the single-window rule, settings, progress details, the
browser-panel messages (status / pause / resume / remove). No display needed.

Usage: daemon_e2e.py BUILD_DIR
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
USER = "fdl-daemon-e2e"


class Conn:
    def __init__(self):
        self.s = socket.socket(socket.AF_UNIX)
        deadline = time.time() + 10
        while True:
            try:
                self.s.connect(os.path.join(tempfile.gettempdir(), "fdl-daemon-" + USER))
                break
            except OSError:
                if time.time() > deadline:
                    raise
                time.sleep(0.1)
        self.buf = b""

    def send(self, obj):
        self.s.sendall(json.dumps(obj).encode() + b"\n")

    def read(self, timeout=15):
        end = time.time() + timeout
        while b"\n" not in self.buf:
            self.s.settimeout(max(0.05, end - time.time()))
            try:
                chunk = self.s.recv(1 << 20)
            except socket.timeout:
                return None
            if not chunk:
                return None
            self.buf += chunk
        line, self.buf = self.buf.split(b"\n", 1)
        return json.loads(line)

    def wait(self, pred, timeout=30):
        end = time.time() + timeout
        while time.time() < end:
            m = self.read(max(0.05, end - time.time()))
            if m is not None and pred(m):
                return m
        return None

    def call(self, obj, timeout=15):
        self.send(obj)
        return self.wait(lambda m: "event" not in m, timeout)


def main():
    build = os.path.abspath(sys.argv[1])
    daemon = os.path.join(build, "daemon", "fdl-daemon")
    tmp = tempfile.mkdtemp(prefix="fdl-daemon-e2e-")
    failures = []
    procs = []
    try:
        src, out, cfg = (os.path.join(tmp, d) for d in ("src", "out", "cfg"))
        for d in (src, out, os.path.join(cfg, "fdl")):
            os.makedirs(d)
        data = os.urandom(4 << 20)
        with open(os.path.join(src, "file.bin"), "wb") as f:
            f.write(data)
        server = subprocess.Popen([sys.executable, "-I", os.path.join(HERE, "..", "support", "server.py"), src,
                                   "--rate", "300000"], stdout=subprocess.PIPE, text=True)
        procs.append(server)
        port = int(server.stdout.readline())
        url = f"http://127.0.0.1:{port}/file.bin"
        # A stand-in yt-dlp that lists a playlist (one private video) and fails every single video.
        bindir = os.path.join(tmp, "bin")
        os.makedirs(bindir)
        with open(os.path.join(bindir, "yt-dlp"), "w") as f:
            f.write("""#!/usr/bin/env python3
import json, sys
if "--flat-playlist" in sys.argv:
    print(json.dumps({"_type": "playlist", "title": "Test list", "entries": [
        {"id": "aaa", "title": "First", "url": "https://www.youtube.com/watch?v=aaa", "duration": 60},
        {"id": "bbb", "title": "[Private video]", "url": "https://www.youtube.com/watch?v=bbb"},
        {"id": "ccc", "title": "Third", "url": "https://www.youtube.com/watch?v=ccc", "duration": 90}]}))
    sys.exit(0)
print("ERROR: [youtube] this stand-in cannot extract videos", file=sys.stderr)
sys.exit(1)
""")
        os.chmod(os.path.join(bindir, "yt-dlp"), 0o755)
        env = dict(os.environ, XDG_CONFIG_HOME=cfg, USER=USER, FDL_GUI="/bin/true",  # no window gets launched
                   PATH=bindir + os.pathsep + os.environ["PATH"])
        import sqlite3
        with sqlite3.connect(os.path.join(cfg, "fdl", "fdl.db")) as c:
            c.execute("create table settings(key TEXT PRIMARY KEY, value TEXT NOT NULL)")
            c.execute("insert into settings values('settings', ?)",
                      (json.dumps({"downloadDir": out, "monitorClipboard": False, "connections": 4, "smartDownloads": False}),))
            c.execute("insert into settings values('smartDefaultApplied', '1')")
            c.execute("insert into settings values('connections16Applied', '1')")
        dlog = open(os.path.join(tmp, "daemon.log"), "w")
        d = subprocess.Popen([daemon], env=env, stdout=dlog, stderr=dlog)
        procs.append(d)

        # 1) A click with nobody to ask: the question waits, and the window that connects gets it.
        host = Conn()
        r = host.call({"type": "add", "url": url, "source": "browser"})
        print("add:", r)
        if not r or not r.get("ok"):
            failures.append(f"add not accepted: {r}")
        time.sleep(0.5)
        win = Conn()
        r = win.call({"type": "subscribe", "rid": 7})
        if not r or not r.get("ok") or r.get("rid") != 7:
            failures.append(f"subscribe: {r}")
        snap = win.wait(lambda m: m.get("event") == "snapshot")
        if not snap or snap["rows"] != [] or snap["settings"].get("smartDownloads") is not False:
            failures.append(f"snapshot: {snap}")
        q = win.wait(lambda m: m.get("event") == "ask")
        print("ask:", q and (q["kind"], q["request"]["url"] == url))
        if not q or q["kind"] != "file" or q["request"]["url"] != url:
            failures.append(f"pending question not delivered: {q}")
        else:
            req = q["request"]
            req["dir"] = os.path.join(out, "Chosen")
            win.send({"type": "answer", "askId": q["askId"],
                      "answer": {"accepted": True, "request": req, "startNow": True, "dirChanged": True, "renamed": False}})
            row = win.wait(lambda m: m.get("event") == "row")
            if not row or row["row"]["rec"]["request"]["url"] != url:
                failures.append(f"no row after the answer: {row}")
            else:
                rid = row["row"]["rec"]["id"]
                # Details only for a download whose dialog is open.
                plain = win.wait(lambda m: m.get("event") == "row" and m["row"]["info"]["state"] == "downloading", 20)
                if plain is None or "segments" in plain["row"]["info"]:
                    failures.append(f"segments sent without watch: {plain}")
                win.send({"type": "watch", "ids": [rid]})
                det = win.wait(lambda m: m.get("event") == "row" and "segments" in m["row"]["info"], 10)
                if not det or not det["row"]["info"]["segments"] or len(det["row"]["info"]["segments"][0]) != 3:
                    failures.append(f"no segment details after watch: {det}")
                # The browser panel's view of it, and pause/resume from there.
                st = host.call({"type": "status"})
                print("status:", st and [(x["name"], x["state"]) for x in st["downloads"]])
                if not st or not st["ok"] or not st["downloads"] or st["downloads"][0]["id"] != rid or st["downloads"][0].get("kind") != "file" or "thumb" not in st["downloads"][0]:
                    failures.append(f"status: {st}")
                host.call({"type": "pause", "ids": [rid]})
                paused = win.wait(lambda m: m.get("event") == "row" and m["row"]["info"]["state"] == "paused", 10)
                if not paused:
                    failures.append("pause from the panel did nothing")
                host.call({"type": "resume", "ids": [rid]})
                done = win.wait(lambda m: m.get("event") == "row" and m["row"]["info"]["state"] == "completed", 60)
                if not done:
                    failures.append("download did not complete")
                else:
                    path = done["row"]["rec"]["path"]
                    print("done:", path)
                    if os.path.dirname(path) != os.path.join(out, "Chosen") or open(path, "rb").read() != data:
                        failures.append(f"file wrong or in the wrong folder: {path}")
                    # The habit was learned from the confirmed dialog (a folder other than the default).
                    with sqlite3.connect(os.path.join(cfg, "fdl", "fdl.db")) as c:
                        habits = c.execute("select value from settings where key='habits'").fetchone()
                    if not habits or "file:127.0.0.1|bin" not in habits[0]:
                        failures.append(f"habit not recorded: {habits}")

        # 2) Another window must not open: the open one is told to show itself.
        second = Conn()
        r = second.call({"type": "subscribe", "single": True, "rid": 1})
        shown = win.wait(lambda m: m.get("event") == "show", 5)
        print("second window:", r, bool(shown))
        if not r or r.get("ok") is not False or not r.get("already") or not shown:
            failures.append(f"single window rule: {r} {shown}")

        # 3) A declined question starts nothing; settings travel to every window.
        host.call({"type": "add", "url": url + "?again", "source": "browser"})
        q = win.wait(lambda m: m.get("event") == "ask")
        if not q:
            failures.append("live question not delivered")
        else:
            win.send({"type": "answer", "askId": q["askId"], "answer": {"accepted": False}})
        time.sleep(1)
        st = host.call({"type": "status"})
        if not st or len(st["downloads"]) != 1:
            failures.append(f"declined question still started something: {st}")
        win.send({"type": "settings", "settings": dict(snap["settings"], maxConcurrent=5, smartDownloads=True)})
        ev = win.wait(lambda m: m.get("event") == "settings", 5)
        if not ev or ev["settings"]["maxConcurrent"] != 5 or ev["settings"]["smartDownloads"] is not True:
            failures.append(f"settings event: {ev}")
        # Smart on and a browser click: the habit says where, no question, it just starts.
        r = host.call({"type": "add", "url": url + "?smart", "source": "browser"})
        row = win.wait(lambda m: m.get("event") == "row" and m["row"]["rec"]["request"]["url"].endswith("?smart"), 15)
        if not row:
            failures.append("smart browser click did not start by itself")
        elif row["row"]["rec"]["request"]["dir"] != os.path.join(out, "Chosen"):
            failures.append(f"smart click ignored the habit's folder: {row['row']['rec']['request']['dir']}")
        # Removing from the panel removes it from every window.
        host.call({"type": "remove", "ids": [row["row"]["rec"]["id"]] if row else [], "deleteFiles": True})
        gone = win.wait(lambda m: m.get("event") == "removed", 10)
        if row and not gone:
            failures.append("remove from the panel was not announced")

        # 3b) A playlist: the window gets the list (private entry marked), and each picked video
        # becomes a download of its own: one failing doesn't touch the other.
        host.call({"type": "add", "handler": "media", "url": "https://www.youtube.com/playlist?list=PLtest", "format": "auto"})
        q = win.wait(lambda m: m.get("event") == "ask" and m.get("kind") == "playlist", 30)
        print("playlist ask:", q and [(e["title"], e["available"]) for e in q["entries"]])
        if not q or [e["available"] for e in q["entries"]] != [True, False, True]:
            failures.append(f"playlist question: {q}")
        else:
            win.send({"type": "answer", "askId": q["askId"], "answer": {"accepted": True, "selected": [0, 1, 2], "option": "v720-mp4"}})
            deadline = time.time() + 30
            names = set()
            while time.time() < deadline and len(names) < 2:
                st = host.call({"type": "status"})
                names = {x["id"] for x in st["downloads"] if x["state"] == "failed"}
                time.sleep(0.5)
            if len(names) != 2:  # the private one is skipped; the other two fail on their own
                failures.append(f"playlist items not queued separately: {names}")

        # 3c) A magnet link arriving as an ordinary "add" becomes a torrent (and a broken one fails
        # with a message instead of hanging). Skipped by a build without BitTorrent support.
        r = host.call({"type": "add", "url": "magnet:?xt=urn:btih:nonsense", "source": "browser"})
        if r and r.get("ok"):
            deadline = time.time() + 20
            tor = None
            while time.time() < deadline and not tor:
                st = host.call({"type": "status"})
                tor = next((x for x in st["downloads"] if x.get("state") == "failed" and "magnet" in x.get("error", "").lower()), None)
                time.sleep(0.5)
            print("magnet:", tor and tor["error"])
            if not tor:
                failures.append("a bad magnet link did not fail with a message")
        else:
            print("magnet: no BitTorrent support in this build:", r)

        # 4) A second daemon does nothing; the first keeps working.
        extra = subprocess.run([daemon], env=env, timeout=10, capture_output=True)
        if extra.returncode != 0 or not host.call({"type": "ping"}):
            failures.append(f"second daemon disturbed the first: rc={extra.returncode}")
        r = host.call({"type": "quit"})
        d.wait(timeout=10)
        print("quit:", r, "exit code", d.returncode)
    finally:
        for p in procs:
            if p.poll() is None:
                p.terminate()
                try:
                    p.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    p.kill()
        if failures:
            try:
                print("daemon log:\n" + open(os.path.join(tmp, "daemon.log")).read()[-2000:])
            except OSError:
                pass
        shutil.rmtree(tmp, ignore_errors=True)
    if failures:
        print("FAIL:\n  " + "\n  ".join(failures))
        return 1
    print("OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
