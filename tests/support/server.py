#!/usr/bin/env python3
"""Static file server with HTTP Range support for fdl's integration tests.

Usage: server.py ROOT [--burst BYTES] [--port N] [--no-range] [--rate BYTES_PER_SEC] [--no-head] [--flaky N] [--hang]
Prints the bound port on the first line of stdout.
"""
import argparse
import http.server
import itertools
import os
import re
import sys
import time
import urllib.parse


def make_handler(root, ranges, rate, head, require_referer=None, require_cookie=None, flaky=0, hang=False, latency=0.0, burst=0):
    requests = itertools.count(1)

    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt, *args):  # quiet
            pass

        def _resolve(self):
            rel = urllib.parse.unquote(urllib.parse.urlsplit(self.path).path).lstrip("/")
            full = os.path.realpath(os.path.join(root, rel))
            if not full.startswith(os.path.realpath(root) + os.sep) or not os.path.isfile(full):
                return None
            return full

        def _headers(self, send_body):
            if latency:
                time.sleep(latency)  # a CDN's time to first byte
            # Expiring links like YouTube's: "?exp=<unix time>" -> 403 once past.
            query = urllib.parse.parse_qs(urllib.parse.urlsplit(self.path).query)
            if "exp" in query and float(query["exp"][0]) < time.time():
                self.send_error(403, "link expired")
                return
            if hang:  # never answer (until the client gives up)
                time.sleep(3600)
                return
            if flaky and next(requests) % flaky == 0:  # every Nth request: transient overload
                self.send_error(503, "try again")
                return
            if require_referer and not self.headers.get("Referer", "").startswith(require_referer):
                self.send_error(403, "bad referer")
                return
            if require_cookie and require_cookie not in self.headers.get("Cookie", ""):
                self.send_error(403, "not logged in")
                return
            full = self._resolve()
            if full is None:
                self.send_error(404)
                return
            size = os.path.getsize(full)
            start, end, status = 0, size - 1, 200
            rng = self.headers.get("Range")
            if ranges and rng:
                m = re.fullmatch(r"bytes=(\d*)-(\d*)", rng.strip())
                if m and (m.group(1) or m.group(2)):
                    if m.group(1):
                        start = int(m.group(1))
                        end = int(m.group(2)) if m.group(2) else size - 1
                    else:  # suffix range
                        start = max(0, size - int(m.group(2)))
                    end = min(end, size - 1)
                    if start > end:
                        self.send_response(416)
                        self.send_header("Content-Range", f"bytes */{size}")
                        self.send_header("Content-Length", "0")
                        self.end_headers()
                        return
                    status = 206
            self.send_response(status)
            ctype = {".m3u8": "application/vnd.apple.mpegurl", ".ts": "video/mp2t"}.get(
                os.path.splitext(full)[1], "application/octet-stream")
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(end - start + 1))
            self.send_header("ETag", f'"{int(os.path.getmtime(full))}-{size}"')
            if ranges:
                self.send_header("Accept-Ranges", "bytes")
            if status == 206:
                self.send_header("Content-Range", f"bytes {start}-{end}/{size}")
            self.end_headers()
            if not send_body:
                return
            with open(full, "rb") as f:
                f.seek(start)
                left = end - start + 1
                chunk = 64 * 1024 if not rate else max(1024, rate // 20)
                t0, sent = time.monotonic(), 0
                try:
                    while left > 0:
                        data = f.read(min(chunk, left))
                        if not data:
                            break
                        self.wfile.write(data)
                        left -= len(data)
                        sent += len(data)
                        if burst and rate:
                            # A token bucket per *connection*: the first `burst` bytes it carries go
                            # at full speed, after that it is held to `rate` (whatever request is on it).
                            self._conn_sent = getattr(self, "_conn_sent", 0) + len(data)
                            if self._conn_sent > burst:
                                if not hasattr(self, "_cap_t0"):
                                    self._cap_t0, self._cap_from = time.monotonic(), burst
                                ahead = (self._conn_sent - self._cap_from) / rate - (time.monotonic() - self._cap_t0)
                                if ahead > 0:
                                    time.sleep(ahead)
                        elif rate:
                            ahead = sent / rate - (time.monotonic() - t0)
                            if ahead > 0:
                                time.sleep(ahead)
                except (BrokenPipeError, ConnectionResetError):
                    pass

        def do_GET(self):
            self._headers(True)

        def do_HEAD(self):
            if not head:
                self.send_error(405)
                return
            self._headers(False)

    return Handler


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("root")
    ap.add_argument("--port", type=int, default=0)
    ap.add_argument("--no-range", action="store_true")
    ap.add_argument("--no-head", action="store_true")
    ap.add_argument("--rate", type=int, default=0, help="per-connection bytes/s")
    ap.add_argument("--require-referer", help="403 unless the Referer starts with this")
    ap.add_argument("--require-cookie", help="403 unless the Cookie header contains this, e.g. sid=1")
    ap.add_argument("--flaky", type=int, default=0, help="answer every Nth request with 503")
    ap.add_argument("--hang", action="store_true", help="accept requests but never answer")
    ap.add_argument("--burst", type=int, default=0, help="with --rate: each connection's first BURST bytes are unthrottled")
    ap.add_argument("--latency", type=float, default=0, help="seconds to wait before answering each request")
    a = ap.parse_args()
    class Server(http.server.ThreadingHTTPServer):
        daemon_threads = True

        def handle_error(self, request, client_address):  # clients abort on purpose
            pass

    srv = Server(
        ("127.0.0.1", a.port), make_handler(a.root, not a.no_range, a.rate, not a.no_head,
                                  a.require_referer, a.require_cookie, a.flaky, a.hang, a.latency, a.burst))
    print(srv.server_address[1], flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    sys.exit(main())
