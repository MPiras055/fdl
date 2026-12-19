#!/usr/bin/env python3
"""End-to-end tests: fdl-cli against tests/support/server.py.

Usage: integration.py PATH_TO_FDL_CLI
"""
import hashlib
import json
import os
import signal
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
CLI = None


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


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


class FdlTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.src = os.path.join(cls.tmp.name, "src")
        os.mkdir(cls.src)
        cls.big = os.path.join(cls.src, "big.bin")
        with open(cls.big, "wb") as f:
            f.write(os.urandom(24 * 1024 * 1024 + 12345))  # odd size: uneven segments
        cls.big_sha = sha256(cls.big)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.out = tempfile.mkdtemp(dir=self.tmp.name)
        self.servers = []

    def tearDown(self):
        for s in self.servers:
            s.close()

    def server(self, *args):
        s = Server(self.src, *args)
        self.servers.append(s)
        return s

    def run_cli(self, *args, timeout=120):
        return subprocess.run([CLI, "-q", *args], capture_output=True, text=True, timeout=timeout)

    def test_segmented_download_matches(self):
        s = self.server()
        out = os.path.join(self.out, "big.bin")
        r = self.run_cli("-n", "16", "-o", out, s.url("big.bin"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(sha256(out), self.big_sha)
        self.assertFalse(os.path.exists(out + ".part"))
        self.assertFalse(os.path.exists(out + ".fdl.json"))

    def test_filename_from_url_and_collision(self):
        s = self.server()
        for expected in ("big.bin", "big (1).bin"):
            r = self.run_cli("-d", self.out, s.url("big.bin"))
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(os.path.basename(r.stdout.strip()), expected)
            self.assertEqual(sha256(os.path.join(self.out, expected)), self.big_sha)

    def test_kill_and_resume(self):
        s = self.server("--rate", str(512 * 1024))  # per connection: ~4 MiB/s with 8 conns
        out = os.path.join(self.out, "big.bin")
        p = subprocess.Popen([CLI, "-q", "-n", "8", "-o", out, s.url("big.bin")],
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(3)
        p.send_signal(signal.SIGKILL)  # no chance to save: relies on the periodic sidecar flush
        p.wait()
        self.assertTrue(os.path.exists(out + ".fdl.json"))
        with open(out + ".fdl.json") as f:
            done = sum(seg[2] for seg in json.load(f)["segments"])
        self.assertGreater(done, 0)
        self.assertLess(done, os.path.getsize(self.big))

        # Resume needs the same URL: restart the server on the same port, unthrottled.
        self.servers.remove(s)
        s.close()
        s2 = Server(self.src, "--port", str(s.port))
        self.servers.append(s2)
        r = self.run_cli("-n", "8", "-o", out, s2.url("big.bin"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(sha256(out), self.big_sha)

    def test_sigint_pause_then_resume(self):
        s = self.server("--rate", str(256 * 1024))
        out = os.path.join(self.out, "big.bin")
        p = subprocess.Popen([CLI, "-q", "-n", "4", "-o", out, s.url("big.bin")],
                             stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        time.sleep(2)
        p.send_signal(signal.SIGINT)
        _, err = p.communicate(timeout=20)
        self.assertEqual(p.returncode, 130, err)
        self.assertTrue(os.path.exists(out + ".part"))
        s.close()
        self.servers.remove(s)
        s2 = Server(self.src, "--port", str(s.port))
        self.servers.append(s2)
        r = self.run_cli("-o", out, s2.url("big.bin"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(sha256(out), self.big_sha)

    def test_no_range_falls_back_to_single_connection(self):
        s = self.server("--no-range")
        out = os.path.join(self.out, "big.bin")
        r = self.run_cli("-n", "8", "-o", out, s.url("big.bin"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(sha256(out), self.big_sha)

    def test_no_head_uses_range_probe(self):
        s = self.server("--no-head")
        out = os.path.join(self.out, "big.bin")
        r = self.run_cli("-n", "4", "-o", out, s.url("big.bin"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(sha256(out), self.big_sha)

    def test_speed_limit(self):
        s = self.server()
        out = os.path.join(self.out, "big.bin")
        limit = 4 * 1024 * 1024
        t0 = time.monotonic()
        r = self.run_cli("-n", "8", "-l", str(limit), "-o", out, s.url("big.bin"))
        elapsed = time.monotonic() - t0
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(sha256(out), self.big_sha)
        rate = os.path.getsize(out) / elapsed
        self.assertLess(abs(rate - limit) / limit, 0.10, f"rate {rate:.0f} B/s vs limit {limit}")

    def test_download_and_extract_zip_in_parallel(self):
        import zipfile
        files = {f"dir{i % 4}/f{i}.bin": os.urandom(200_000 + i * 1000) for i in range(40)}
        zpath = os.path.join(self.src, "bundle.zip")
        with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
            for name, data in files.items():
                z.writestr(name, data)
        s = self.server()
        r = self.run_cli("-x", "-d", self.out, s.url("bundle.zip"))
        self.assertEqual(r.returncode, 0, r.stderr)
        archive, dest = r.stdout.split("\n")[:2]
        self.assertEqual(os.path.basename(dest), "bundle")
        for name, data in files.items():
            with open(os.path.join(dest, name), "rb") as f:
                self.assertEqual(f.read(), data, name)
        os.remove(zpath)

    def test_download_and_extract_tarball(self):
        import io
        import tarfile
        tpath = os.path.join(self.src, "pkg.tar.gz")
        with tarfile.open(tpath, "w:gz") as t:
            data = b"hello fdl\n" * 1000
            info = tarfile.TarInfo("pkg/readme.txt")
            info.size = len(data)
            t.addfile(info, io.BytesIO(data))
        s = self.server()
        r = self.run_cli("-x", "-d", self.out, s.url("pkg.tar.gz"))
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(os.path.join(self.out, "pkg", "pkg", "readme.txt"), "rb") as f:
            self.assertEqual(f.read(), data)
        os.remove(tpath)

    def test_adaptive_ramps_up_on_per_connection_limit(self):
        # Each connection is capped at 1 MiB/s, so every extra one helps: the controller
        # should start at 8 and leave slow start at the 16-connection maximum.
        s = self.server("--rate", str(1024 * 1024))
        out = os.path.join(self.out, "big.bin")
        p = subprocess.run([CLI, "-n", "16", "-o", out, s.url("big.bin")],
                           capture_output=True, text=True, timeout=120)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(sha256(out), self.big_sha)
        targets = [int(m) for m in __import__("re").findall(r"conns \d+/(\d+)", p.stderr)]
        self.assertTrue(targets and targets[0] <= 8, targets[:5])
        self.assertEqual(max(targets), 16, targets)

    def test_chunked_requests(self):
        s = self.server()
        out = os.path.join(self.out, "big.bin")
        r = self.run_cli("-n", "4", "--chunk", "1m", "-o", out, s.url("big.bin"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(sha256(out), self.big_sha)

    def test_resume_with_new_url_via_resume_key(self):
        alias = os.path.join(self.src, "alias.bin")
        if not os.path.exists(alias):
            os.symlink(self.big, alias)
        s = self.server("--rate", str(400 * 1024))
        out = os.path.join(self.out, "big.bin")
        p = subprocess.Popen([CLI, "-q", "-n", "4", "--resume-key", "k1", "-o", out, s.url("big.bin")],
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(2.5)
        p.send_signal(signal.SIGINT)
        p.wait(timeout=20)
        with open(out + ".fdl.json") as f:
            before = sum(seg[2] for seg in json.load(f)["segments"])
        self.assertGreater(before, 0)
        s2 = self.server()
        # Different URL, same key: must continue, not restart.
        r = self.run_cli("-n", "4", "--resume-key", "k1", "-o", out, s2.url("alias.bin"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(sha256(out), self.big_sha)
        self.assertFalse(os.path.exists(os.path.join(self.out, "big (1).bin")))

    def test_checksum_verified(self):
        s = self.server()
        out = os.path.join(self.out, "big.bin")
        r = self.run_cli("-n", "8", "-o", out, "--checksum", "SHA-256:" + self.big_sha.upper(), s.url("big.bin"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(sha256(out), self.big_sha)

    def test_checksum_mismatch_fails(self):
        s = self.server()
        out = os.path.join(self.out, "big.bin")
        r = self.run_cli("-o", out, "--checksum", "md5:" + "0" * 32, s.url("big.bin"))
        self.assertEqual(r.returncode, 1)
        self.assertIn("checksum mismatch (md5)", r.stderr)
        self.assertTrue(os.path.exists(out))  # kept for inspection

    def test_full_disk_fails_at_once(self):
        # A huge sparse file (1 PiB where allowed): no test disk can hold it, so preallocation must refuse it
        # immediately instead of downloading until the disk is full.
        # (Some filesystems cap file size, e.g. ext4 at 16 TiB: take the largest they accept.)
        with open(os.path.join(self.src, "huge.bin"), "wb") as f:
            for bits in (50, 44, 43, 42, 41):
                try:
                    f.truncate(1 << bits)
                    break
                except OSError:
                    continue
            else:
                self.skipTest("this filesystem cannot make a large sparse file")
        try:
            s = self.server()
            start = time.monotonic()
            r = self.run_cli("-d", self.out, s.url("huge.bin"), timeout=30)
            self.assertEqual(r.returncode, 1, r.stderr)
            self.assertIn("cannot reserve", r.stderr)
            self.assertLess(time.monotonic() - start, 10)
            self.assertEqual(os.listdir(self.out), [])  # no .part / .fdl.json left
        finally:
            os.remove(os.path.join(self.src, "huge.bin"))

    def test_pause_while_probing_a_silent_server_is_quick(self):
        # The probe blocks on a server that never answers; stopping must not wait for it
        # (probes run on the engine's probe threads, which are joined at shutdown).
        s = self.server("--hang")
        p = subprocess.Popen([CLI, "-q", "-d", self.out, s.url("big.bin")],
                             stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        time.sleep(1)
        start = time.monotonic()
        p.send_signal(signal.SIGINT)
        _, err = p.communicate(timeout=15)
        self.assertLess(time.monotonic() - start, 3, err)
        self.assertEqual(p.returncode, 130, err)

    def test_404_fails(self):
        s = self.server()
        r = self.run_cli("-d", self.out, s.url("missing.bin"))
        self.assertEqual(r.returncode, 1)
        self.assertIn("404", r.stderr)


class HlsTests(unittest.TestCase):
    """HLS playlists of random "fragments" (the engine never looks inside them)."""

    N = 60

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.src = os.path.join(cls.tmp.name, "src")
        os.mkdir(cls.src)
        frags = [os.urandom(50_000 + i * 1_700) for i in range(cls.N)]
        cls.plain = b"".join(frags)

        def write(name, data):
            with open(os.path.join(cls.src, name), "wb") as f:
                f.write(data)

        def playlist(name, body, endlist=True):
            write(name, ("#EXTM3U\n#EXT-X-TARGETDURATION:2\n" + body + ("#EXT-X-ENDLIST\n" if endlist else "")).encode())

        for i, d in enumerate(frags):
            write(f"seg{i}.ts", d)
        playlist("plain.m3u8", "".join(f"#EXTINF:2.0,\nseg{i}.ts\n" for i in range(cls.N)))
        playlist("missing.m3u8", "#EXTINF:2,\nseg0.ts\n#EXTINF:2,\nnot-there.ts\n#EXTINF:2,\nseg1.ts\n")
        playlist("live.m3u8", "#EXTINF:2,\nseg0.ts\n", endlist=False)

        # Init section + byte ranges into one file; every other range continues the last one.
        init = os.urandom(1000)
        write("all.mp4", init + cls.plain)
        body, pos = '#EXT-X-MAP:URI="all.mp4",BYTERANGE="1000@0"\n', 1000
        for i, d in enumerate(frags):
            body += f"#EXTINF:2,\n#EXT-X-BYTERANGE:{len(d)}" + (f"@{pos}" if i % 2 == 0 else "") + "\nall.mp4\n"
            pos += len(d)
        playlist("ranges.m3u8", body)
        cls.ranges = init + cls.plain

        # AES-128: explicit IV for the first half, media-sequence IV (from 7) for the rest.
        cls.has_openssl = subprocess.run(["openssl", "version"], capture_output=True).returncode == 0
        if cls.has_openssl:
            key = os.urandom(16)
            write("key.bin", key)
            body = "#EXT-X-MEDIA-SEQUENCE:7\n"
            for i, d in enumerate(frags):
                explicit = i < cls.N // 2
                iv = "000102030405060708090a0b0c0d0e0f" if explicit else f"{7 + i:032x}"
                if i == 0:
                    body += '#EXT-X-KEY:METHOD=AES-128,URI="key.bin",IV=0x' + iv + "\n"
                if i == cls.N // 2:
                    body += '#EXT-X-KEY:METHOD=AES-128,URI="key.bin"\n'
                enc = subprocess.run(["openssl", "enc", "-aes-128-cbc", "-K", key.hex(), "-iv", iv],
                                     input=d, capture_output=True, check=True).stdout
                write(f"enc{i}.ts", enc)
                body += f"#EXTINF:2,\nenc{i}.ts\n"
            playlist("aes.m3u8", body)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.out = tempfile.mkdtemp(dir=self.tmp.name)
        self.servers = []

    def tearDown(self):
        for s in self.servers:
            s.close()

    def server(self, *args):
        s = Server(self.src, *args)
        self.servers.append(s)
        return s

    def run_cli(self, *args, timeout=120):
        return subprocess.run([CLI, "-q", *args], capture_output=True, text=True, timeout=timeout)

    def assertClean(self, out):
        for suffix in (".part", ".fdl.json", ".fdlfrags"):
            self.assertFalse(os.path.exists(out + suffix), suffix)

    def fetch(self, playlist, expected, *server_args):
        s = self.server(*server_args)
        out = os.path.join(self.out, "video.ts")
        r = self.run_cli("-n", "8", "-o", out, s.url(playlist))
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(out, "rb") as f:
            self.assertTrue(f.read() == expected, "output differs from the joined fragments")
        self.assertClean(out)

    def test_hls_fragments_joined_in_order(self):
        self.fetch("plain.m3u8", self.plain)

    def test_hls_init_section_and_byte_ranges(self):
        self.fetch("ranges.m3u8", self.ranges)

    def test_hls_aes128(self):
        if not self.has_openssl:
            self.skipTest("openssl CLI not available")
        self.fetch("aes.m3u8", self.plain)

    def test_hls_flaky_server_retries(self):
        self.fetch("plain.m3u8", self.plain, "--flaky", "4")

    def test_hls_kill_and_resume(self):
        s = self.server("--rate", "100000")  # per connection
        out = os.path.join(self.out, "video.ts")
        p = subprocess.Popen([CLI, "-q", "-n", "8", "-o", out, s.url("plain.m3u8")],
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(3)
        p.send_signal(signal.SIGKILL)
        p.wait()
        with open(out + ".fdl.json") as f:
            side = json.load(f)
        self.assertTrue(side["hls"])
        self.assertGreater(side["appended"], 0)
        self.assertLess(side["appended"], self.N)
        self.assertGreaterEqual(os.path.getsize(out + ".part"), side["bytes"])

        self.servers.remove(s)
        s.close()
        s2 = Server(self.src, "--port", str(s.port))
        self.servers.append(s2)
        r = self.run_cli("-n", "8", "-o", out, s2.url("plain.m3u8"))
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(out, "rb") as f:
            self.assertTrue(f.read() == self.plain, "resumed output differs (duplicated or lost fragment?)")
        self.assertClean(out)

    def test_hls_resumes_across_renewed_media_links(self):
        # Media jobs key their parts by "media:<extractor>:<id>:<format>". Ids used to carry
        # the site's access token; renewed links bring a new one, and resuming must still work.
        s = self.server("--rate", "100000")
        out = os.path.join(self.out, "video.ts")
        p = subprocess.Popen([CLI, "-q", "-n", "4", "--resume-key", "media:Generic:777?token=old&x=1:hls-1", "-o", out,
                              s.url("plain.m3u8")], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(3)
        p.send_signal(signal.SIGKILL)
        p.wait()
        with open(out + ".fdl.json") as f:
            appended = json.load(f)["appended"]
        self.assertGreater(appended, 0)
        # Take the fragments already in the file off the server: only a real resume succeeds.
        hidden = []
        for i in range(appended):
            src = os.path.join(self.src, f"seg{i}.ts")
            os.rename(src, src + ".hidden")
            hidden.append(src)
        try:
            self.servers.remove(s)
            s.close()
            s2 = Server(self.src, "--port", str(s.port))
            self.servers.append(s2)
            r = self.run_cli("-n", "8", "--resume-key", "media:Generic:777:hls-1", "-o", out, s2.url("plain.m3u8"))
            self.assertEqual(r.returncode, 0, r.stderr)
            with open(out, "rb") as f:
                self.assertTrue(f.read() == self.plain, "resumed output differs")
        finally:
            for src in hidden:
                os.rename(src + ".hidden", src)

    def test_hls_missing_fragment_fails_instead_of_skipping(self):
        s = self.server()
        out = os.path.join(self.out, "video.ts")
        r = self.run_cli("-o", out, s.url("missing.m3u8"))
        self.assertEqual(r.returncode, 1)
        self.assertIn("404", r.stderr)
        self.assertFalse(os.path.exists(out))

    def test_hls_live_is_rejected(self):
        s = self.server()
        r = self.run_cli("-d", self.out, s.url("live.m3u8"))
        self.assertEqual(r.returncode, 1)
        self.assertIn("live", r.stderr)


if __name__ == "__main__":
    CLI = os.path.abspath(sys.argv.pop(1))
    unittest.main(verbosity=2)
