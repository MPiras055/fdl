#!/usr/bin/env python3
"""End-to-end test of media downloads: extension message -> fdl-host -> fdl-daemon ->
(fake) yt-dlp -> engine downloads video+audio streams -> ffmpeg merge/convert.

A fake yt-dlp prints YouTube-like JSON whose stream URLs point at tests/support/server.py. The
first lookup hands out links that expire after a few seconds, so the download has to
re-resolve and resume (HTTP 403 path). A second page offers HLS streams like a streaming
site would: AES-128 encrypted video, two audio languages and subtitles (a segmented HLS
WebVTT and a plain .vtt); the server answers every 7th request with 503.

Usage: media_e2e.py BUILD_DIR      (needs ffmpeg/ffprobe; runs the daemon, no display needed)
"""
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

FAKE_YTDLP = r'''#!/usr/bin/env python3
import json, os, sys, time
state = os.path.join(os.path.dirname(os.path.abspath(__file__)), "calls")
calls = int(open(state).read()) if os.path.exists(state) else 0
open(state, "w").write(str(calls + 1))
base = os.environ["FDL_TEST_BASE"]
url = sys.argv[-1]
tag = "b" if "expiring-b" in url else ""  # a second, independent expiring site
if "expiring-page" in url or "expiring-b" in url:
    # Like some streaming sites: links live for a while, then the stored playlist link is dead too
    # (403) and only a fresh page visit ("visit=2" here) gives working ones.
    if "visit=1" in url and os.path.exists(state + ".expiring" + tag):
        print("ERROR: [generic] 777?token=old: Unable to download webpage: HTTP Error 403: Forbidden", file=sys.stderr)
        sys.exit(1)
    open(state + ".expiring" + tag, "w").write("1")
    hls = os.environ["FDL_TEST_HLS"]
    exp = time.time() + (1.5 if "visit=1" in url else 3600)
    lines = [l if l.startswith("#") or not l.strip() else f"{l}?exp={exp}" for l in open(os.path.join(hls, "video.m3u8")).read().splitlines()]
    name = f"exp_{calls}.m3u8"
    open(os.path.join(hls, name), "w").write("\n".join(lines) + "\n")
    token = "old" if "visit=1" in url else "new"
    print(json.dumps({"id": f"777?token={token}", "title": "Expiring", "extractor_key": "Generic", "duration": 20, "formats": [
        {"format_id": "hls-1500", "ext": "mp4", "vcodec": "avc1.4d401f", "acodec": "none", "height": 720, "tbr": 1500,
         "protocol": "m3u8_native", "url": f"{base}/hls/{name}?exp={exp}"}]}))
    sys.exit(0)
exp = time.time() + (4 if calls == 0 else 3600)   # first links die quickly
def fmt(fid, name, ext, vcodec, acodec, height=None, size=None):
    f = {"format_id": fid, "ext": ext, "vcodec": vcodec, "acodec": acodec, "protocol": "https",
         "url": f"{base}/{name}?exp={exp}", "filesize": size,
         "downloader_options": {"http_chunk_size": 262144},
         "http_headers": {"User-Agent": "fake-ytdlp-test"}}
    if height: f.update(height=height, fps=30, tbr=2000)
    else: f.update(abr=128)
    return f
if "hls-page" in sys.argv[-1]:
    print(json.dumps({"id": "hls1", "title": "HLS Show", "extractor_key": "Generic", "duration": 20, "formats": [
        {"format_id": "audio-English", "ext": "mp4", "vcodec": "none", "protocol": "m3u8_native",
         "language": "eng", "url": f"{base}/hls/audio.m3u8"},
        {"format_id": "audio-Italian", "ext": "mp4", "vcodec": "none", "protocol": "m3u8_native",
         "language": "ita", "url": f"{base}/hls/audio_ita.m3u8"},
        {"format_id": "hls-1500", "ext": "mp4", "vcodec": "avc1.4d401f", "acodec": "none", "height": 720,
         "tbr": 1500, "protocol": "m3u8_native", "url": f"{base}/hls/video.m3u8"}],
        "subtitles": {"ita": [{"ext": "unknown_video", "url": f"{base}/hls/subs_ita.m3u8"}],
                      "en": [{"ext": "vtt", "url": f"{base}/hls/en.vtt"}],
                      "deu": [{"ext": "vtt", "url": f"{base}/hls/de.vtt"}]}}))
    sys.exit(0)
print(json.dumps({"id": "test123", "title": "Test Clip: E2E", "extractor_key": "Youtube", "duration": 20,
    "formats": [fmt("140", "audio.m4a", "m4a", "none", "mp4a.40.2", size=os.path.getsize(os.environ["FDL_TEST_AUDIO"])),
                fmt("136", "video.mp4", "mp4", "avc1.4d401f", "none", height=720, size=os.path.getsize(os.environ["FDL_TEST_VIDEO"]))]}))
'''


def native(host, msg, timeout=150):
    data = json.dumps(msg).encode()
    out = subprocess.run([host], input=struct.pack("=I", len(data)) + data, capture_output=True, timeout=timeout).stdout
    n = struct.unpack("=I", out[:4])[0]
    return json.loads(out[4:4 + n])


def streams(path):
    out = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "stream=codec_type", "-of", "csv=p=0", path],
                         capture_output=True, text=True).stdout.split()
    return sorted(out)


def wait_for(db, row_id, timeout=120):
    deadline = time.time() + timeout
    while time.time() < deadline:
        try:
            with sqlite3.connect(db) as c:
                r = c.execute("select status, path from downloads where id=?", (row_id,)).fetchone()
            if r and r[0] in ("completed", "failed"):
                return r
        except sqlite3.Error:
            pass
        time.sleep(0.5)
    return None


def main():
    build = os.path.abspath(sys.argv[1])
    daemon, host = os.path.join(build, "daemon", "fdl-daemon"), os.path.join(build, "host", "fdl-host")
    tmp = tempfile.mkdtemp(prefix="fdl-media-")
    try:
        src, out, cfg, bindir = (os.path.join(tmp, d) for d in ("src", "out", "cfg", "bin"))
        for d in (src, out, os.path.join(cfg, "fdl"), bindir):
            os.makedirs(d)
        video, audio = os.path.join(src, "video.mp4"), os.path.join(src, "audio.m4a")
        subprocess.run(["ffmpeg", "-loglevel", "error", "-f", "lavfi", "-i", "testsrc=duration=20:size=1280x720:rate=30",
                        "-c:v", "libx264", "-preset", "ultrafast", "-g", "60", "-b:v", "1500k", "-an", video], check=True)
        subprocess.run(["ffmpeg", "-loglevel", "error", "-f", "lavfi", "-i", "sine=duration=20", "-c:a", "aac", "-vn",
                        audio], check=True)
        hls = os.path.join(src, "hls")
        os.makedirs(hls)
        with open(os.path.join(hls, "key.bin"), "wb") as f:
            f.write(os.urandom(16))
        with open(os.path.join(tmp, "keyinfo"), "w") as f:
            f.write("key.bin\n" + os.path.join(hls, "key.bin") + "\n")
        audio_ita = os.path.join(src, "audio_ita.m4a")  # told apart by its sample rate
        subprocess.run(["ffmpeg", "-loglevel", "error", "-f", "lavfi", "-i", "sine=frequency=880:duration=20",
                        "-ar", "48000", "-c:a", "aac", "-vn", audio_ita], check=True)
        for name, inp, extra in (("video", video, ["-hls_key_info_file", os.path.join(tmp, "keyinfo")]),
                                 ("audio", audio, []), ("audio_ita", audio_ita, [])):
            subprocess.run(["ffmpeg", "-loglevel", "error", "-i", inp, "-c", "copy", "-f", "hls", "-hls_time", "2",
                            "-hls_playlist_type", "vod", "-hls_segment_filename", os.path.join(hls, name + "%03d.ts"),
                            *extra, os.path.join(hls, name + ".m3u8")], check=True)
        vtt = ["WEBVTT\n\n00:01.000 --> 00:02.000\nUno\n", "WEBVTT\n\n00:11.000 --> 00:12.000\nDue\n"]
        for i, text in enumerate(vtt):
            with open(os.path.join(hls, f"sub{i}.vtt"), "w") as f:
                f.write(text)
        with open(os.path.join(hls, "subs_ita.m3u8"), "w") as f:
            f.write("#EXTM3U\n#EXT-X-TARGETDURATION:10\n#EXTINF:10,\nsub0.vtt\n#EXTINF:10,\nsub1.vtt\n#EXT-X-ENDLIST\n")
        with open(os.path.join(hls, "en.vtt"), "w") as f:
            f.write("WEBVTT\n\n00:01.000 --> 00:02.000\nOne\n")
        fake = os.path.join(bindir, "yt-dlp")
        with open(fake, "w") as f:
            f.write(FAKE_YTDLP)
        os.chmod(fake, 0o755)

        server = subprocess.Popen([sys.executable, "-I", os.path.join(HERE, "..", "support", "server.py"), src, "--rate", "100000",
                                   "--flaky", "7"],
                                  stdout=subprocess.PIPE, text=True)
        port = int(server.stdout.readline())
        db = os.path.join(cfg, "fdl", "fdl.db")
        with sqlite3.connect(db) as c:
            c.execute("create table settings(key TEXT PRIMARY KEY, value TEXT NOT NULL)")
            c.execute("insert into settings values('settings', ?)",
                      (json.dumps({"downloadDir": out, "monitorClipboard": False, "connections": 4, "smartDownloads": True}),))
            # What fdl has learned about this site: always 720p MP4, into a folder of its own.
            c.execute("insert into settings values('habits', ?)", (json.dumps({"site:youtube.com": [
                {"dir": os.path.join(out, "Habit"), "renamed": False, "format": "v720-mp4", "audio": "",
                 "subs": [], "subFormat": "vtt", "at": 1}]}),))
        env = dict(os.environ, XDG_CONFIG_HOME=cfg, USER="fdl-media-test", QT_QPA_PLATFORM="offscreen",
                   PATH=bindir + os.pathsep + os.environ["PATH"], FDL_TEST_BASE=f"http://127.0.0.1:{port}",
                   FDL_TEST_VIDEO=video, FDL_TEST_AUDIO=audio, FDL_TEST_HLS=hls)
        os.environ.update({k: env[k] for k in ("XDG_CONFIG_HOME", "USER", "PATH", "FDL_TEST_BASE",
                                                 "FDL_TEST_VIDEO", "FDL_TEST_AUDIO", "FDL_TEST_HLS", "QT_QPA_PLATFORM")})
        dlog = open(os.path.join(tmp, "daemon.log"), "w")
        g = subprocess.Popen([daemon], env=env, stdout=dlog, stderr=dlog)
        time.sleep(1.5)
        failures = []
        try:
            page = "https://www.youtube.com/watch?v=test123"
            reply = native(host, {"type": "formats", "url": page})
            ids = [o["id"] for o in reply.get("options", [])]
            print("formats:", reply.get("title"), ids)
            if ids != ["v720-mp4", "a-mp3", "a-m4a"]:
                failures.append(f"unexpected options {ids}")

            # 1) 720p MP4: two streams, links expire mid-download -> refresh, then merge.
            r = native(host, {"type": "add", "handler": "media", "url": page, "format": "v720-mp4", "title": "Test Clip: E2E"})
            if not r.get("ok"):
                failures.append(f"add failed: {r}")
            res = wait_for(db, 1)
            print("mp4:", res)
            if not res or res[0] != "completed":
                failures.append(f"mp4 download did not complete: {res}")
            else:
                if streams(res[1]) != ["audio", "video"]:
                    failures.append(f"merged file streams: {streams(res[1])}")
                dur = float(subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of",
                                            "csv=p=0", res[1]], capture_output=True, text=True).stdout or 0)
                if abs(dur - 20) > 0.5:
                    failures.append(f"merged duration {dur}s, expected 20s (truncated part?)")
                left = [f for f in os.listdir(os.path.dirname(res[1])) if ".f13" in f or "fdltmp" in f]
                if left:
                    failures.append(f"leftover part files: {left}")
            calls = int(open(os.path.join(bindir, "calls")).read())
            print("yt-dlp lookups:", calls)
            if calls < 2:
                failures.append("expired links were never refreshed")

            # 2) MP3: audio stream converted by ffmpeg into the Music folder.
            native(host, {"type": "add", "handler": "media", "url": page, "format": "a-mp3", "title": "Test Clip: E2E"})
            res = wait_for(db, 2)
            print("mp3:", res)
            if not res or res[0] != "completed" or not res[1].endswith(".mp3") or "/Music/" not in res[1]:
                failures.append(f"mp3: {res}")
            elif streams(res[1]) != ["audio"]:
                failures.append(f"mp3 streams: {streams(res[1])}")

            # 3) HLS: encrypted video + separate audio playlist -> fetched by fdl, merged.
            hls_page = "https://stream.example/hls-page"
            reply = native(host, {"type": "formats", "url": hls_page})
            ids = [o["id"] for o in reply.get("options", [])]
            print("hls formats:", ids, "audio:", reply.get("audio"), "subs:", reply.get("subtitles"))
            if [a["id"] for a in reply.get("audio", [])] != ["eng", "ita"]:
                failures.append(f"formats reply audio tracks: {reply.get('audio')}")
            if sorted(x["id"] for x in reply.get("subtitles", [])) != ["deu", "en", "ita"] or \
                    any(x["selected"] for x in reply.get("subtitles", [])):
                failures.append(f"formats reply subtitles: {reply.get('subtitles')}")
            # A stale yt-dlp leftover under the video part's name: the engine must dodge it.
            planted = "HLS Show.fhls-1500.mp4.part"
            os.makedirs(os.path.join(out, "Video"), exist_ok=True)
            with open(os.path.join(out, "Video", planted), "w") as f:
                f.write("stale")
            native(host, {"type": "add", "handler": "media", "url": hls_page, "format": "v720-mp4", "title": "HLS Show",
                          "audio": "ita", "subs": ["ita", "en"], "subFormat": "srt"})
            res = wait_for(db, 3)
            print("hls:", res)
            if not res or res[0] != "completed" or not res[1].endswith(".mp4"):
                failures.append(f"hls download did not complete: {res}")
            else:
                if streams(res[1]) != ["audio", "video"]:
                    failures.append(f"hls merged streams: {streams(res[1])}")
                durs = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "stream=codec_type,duration", "-of",
                                       "csv=p=0", res[1]], capture_output=True, text=True).stdout.split()
                lens = {t: float(d) for t, d in (x.split(",") for x in durs) if d not in ("", "N/A")}
                print("hls stream durations:", lens)
                if any(abs(v - 20) > 0.5 for v in lens.values()) or len(lens) != 2:
                    failures.append(f"hls stream durations {lens}, expected 20s each (gap/desync?)")
                rate = subprocess.run(["ffprobe", "-v", "error", "-select_streams", "a", "-show_entries",
                                       "stream=sample_rate", "-of", "csv=p=0", res[1]], capture_output=True, text=True).stdout.strip()
                if rate != "48000":
                    failures.append(f"hls audio sample rate {rate}: the Italian track (48 kHz) was not chosen")
                folder = os.path.dirname(res[1])
                left = [f for f in os.listdir(folder) if f != planted and
                        ("fdlfrags" in f or ".fhls" in f or ".part" in f or ".faudio" in f)]
                if left:
                    failures.append(f"hls leftovers: {left}")
                stem = os.path.join(folder, "HLS Show")
                try:  # SRT: segmented VTT joined, then converted; the .vtt removed
                    ita = open(stem + ".ita.srt").read()
                    if not ita.startswith("1\n00:00:01,000 --> 00:00:02,000\nUno\n") or "2\n00:00:11,000" not in ita:
                        failures.append(f"Italian SRT wrong: {ita!r}")
                    if "One" not in open(stem + ".en.srt").read():
                        failures.append("English SRT wrong")
                except OSError as e:
                    failures.append(f"subtitle file missing: {e}")
                for unwanted in (".ita.vtt", ".en.vtt", ".deu.vtt", ".deu.srt"):
                    if os.path.exists(stem + unwanted):
                        failures.append(f"unexpected subtitle file {unwanted}")

            # The subtitle choice is remembered and preselected next time.
            with sqlite3.connect(db) as c:
                saved = json.loads(c.execute("select value from settings where key='settings'").fetchone()[0])
            if saved.get("subtitleLanguages") != ["ita", "en"] or saved.get("subtitleFormat") != "srt":
                failures.append(f"subtitle choice not remembered: {saved.get('subtitleLanguages')} {saved.get('subtitleFormat')}")
            reply = native(host, {"type": "formats", "url": hls_page})
            chosen = sorted(x["id"] for x in reply.get("subtitles", []) if x["selected"])
            if chosen != ["en", "ita"] or reply.get("subtitleFormat") != "srt":
                failures.append(f"remembered subtitles not preselected: {chosen} {reply.get('subtitleFormat')}")

            # 4) A failure keeps its reason in the database.
            native(host, {"type": "add", "url": f"http://127.0.0.1:{port}/missing.bin", "silent": True})
            res = wait_for(db, 4)
            with sqlite3.connect(db) as c:
                err = c.execute("select error from downloads where id=4").fetchone()
            print("missing:", res, err)
            if not res or res[0] != "failed" or not err or "404" not in err[0]:
                failures.append(f"failure reason not stored: {res} {err}")

            # 6) Prefetch: the browser saw a video; the format menu that follows needs no new lookup.
            calls_file = os.path.join(bindir, "calls")
            calls = lambda: int(open(calls_file).read())
            page = "https://stream.example/hls-page?prefetch=1"
            before = calls()
            native(host, {"type": "prefetch", "url": page})
            deadline = time.time() + 15
            while calls() == before and time.time() < deadline:
                time.sleep(0.1)
            time.sleep(1)  # the fake yt-dlp has written its counter; let the lookup finish
            t0 = time.monotonic()
            reply = native(host, {"type": "formats", "url": page})
            took = time.monotonic() - t0
            print(f"prefetch: lookups {before} -> {calls()}, menu answered in {took:.2f} s")
            if calls() != before + 1 or not reply.get("ok") or took > 1.0:
                failures.append(f"prefetch didn't serve the menu: lookups {before}->{calls()}, ok={reply.get('ok')}, {took:.2f} s")

            # 5) Links that expire and can't be renewed: the job explains what to
            #    do, and adding the video again with fresh links continues the same download.
            first = "https://stream.example/expiring-page?visit=1"
            native(host, {"type": "add", "handler": "media", "url": first, "format": "v720-mp4", "title": "Expiring",
                          "audio": "", "subs": []})
            res = wait_for(db, 5)
            with sqlite3.connect(db) as c:
                err = c.execute("select error from downloads where id=5").fetchone()
            print("expired:", res, (err[0][:90] + "…") if err else None)
            if not res or res[0] != "failed" or "Open the video page" not in (err[0] if err else ""):
                failures.append(f"expired links: no helpful failure: {res} {err}")
            native(host, {"type": "add", "handler": "media", "url": "https://stream.example/expiring-page?visit=2",
                          "format": "v720-mp4", "title": "Expiring", "audio": "", "subs": []})
            time.sleep(2)
            res = wait_for(db, 5)
            with sqlite3.connect(db) as c:
                rows = c.execute("select id, status from downloads where id >= 5").fetchall()
            print("continued:", res, rows)
            if rows != [(5, "completed")]:
                failures.append(f"re-adding didn't continue the download: {rows}")
            elif abs(float(subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0",
                                           res[1]], capture_output=True, text=True).stdout or 0) - 20) > 0.5:
                failures.append("continued download is not the full 20 s")

            # 8) Links that expire and whose saved address is dead too, but the page it came from
            #    still gives fresh ones: the job gets them by itself, with no second click.
            with sqlite3.connect(db) as c:
                last = c.execute("select max(id) from downloads").fetchone()[0]
            r = native(host, {"type": "add", "handler": "media", "url": "https://stream.example/expiring-b?visit=1",
                              "pageUrl": "https://stream.example/expiring-b?visit=2", "format": "v720-mp4",
                              "title": "Self Healing", "audio": "", "subs": []})
            res = wait_for(db, last + 1, 150)
            print("self-healing:", res)
            if not r.get("ok") or not res or res[0] != "completed":
                failures.append(f"links not refreshed through the page: {r} {res}")
            elif abs(float(subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=duration", "-of", "csv=p=0",
                                           res[1]], capture_output=True, text=True).stdout or 0) - 20) > 0.5:
                failures.append("self-healed download is not the full 20 s")

            # 7) Smart downloads: "auto" from the extension, a consistent history for the site:
            #    no dialog (it would block here), the remembered quality and folder are used.
            with sqlite3.connect(db) as c:
                last = c.execute("select max(id) from downloads").fetchone()[0]
            r = native(host, {"type": "add", "handler": "media", "url": "https://www.youtube.com/watch?v=test123",
                              "format": "auto", "title": "Smart Clip", "pageUrl": "https://www.youtube.com/watch?v=test123"})
            res = wait_for(db, last + 1)
            print("smart:", res)
            if not r.get("ok") or not res or res[0] != "completed":
                failures.append(f"smart download did not run by itself: {r} {res}")
            elif os.path.join(out, "Habit") != os.path.dirname(res[1]) or not res[1].endswith(".mp4"):
                failures.append(f"smart download ignored the remembered folder/format: {res[1]}")
        finally:
            g.terminate()
            g.wait()
            server.terminate()
            server.wait()
        if failures:
            print("FAIL:\n  " + "\n  ".join(failures))
            print("daemon log:\n" + open(os.path.join(tmp, "daemon.log")).read()[-3000:])
            return 1
        print("OK")
        return 0
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
