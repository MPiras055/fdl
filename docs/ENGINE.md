# The fdl download engine, explained

This document explains everything that happens inside `fdl_core` when something is
downloaded: the network background you need first, then the engine piece by piece, then
its threads, memory, locks and hot spots, and finally where the seams for a refactor are.

It describes the code as of October 2026 (`core/src/Engine.cpp` ≈ 1350 lines,
`IoQueue.cpp`, `Hls.cpp`, `Probe.cpp`, …). File and function names are given so you can
follow along in the source. Measurements come from `tests/bench.py` and `perf` on this
machine (8 cores, NVMe, Fedora 43, libcurl 8.15 with OpenSSL 3.5 and nghttp2).

**Contents**

- [Part I — Background](#part-i--background): URLs, HTTP, byte ranges, connections, HLS, libcurl
- [Part II — The engine](#part-ii--the-engine): structure, lifecycle, every subsystem
- [Part III — Performance anatomy](#part-iii--performance-anatomy): threads, allocations, contention, hot paths
- [Part IV — Seams for the refactor](#part-iv--seams-for-the-refactor)

---

# Part I — Background

## 1. What a URL is

A URL names a resource and says how to fetch it:

```
https://user:pw@cdn.example.com:8443/videos/ep1/seg_0042.ts?token=abc&exp=1797675738#t=10
\___/   \_____/ \_____________/ \__/\______________________/ \_______________________/ \___/
scheme  userinfo     host       port          path                   query           fragment
```

| Part | Meaning | In fdl |
|------|---------|--------|
| scheme | protocol: `http`, `https` (HTTP over TLS), `ftp`, … | `Url::parse` lower-cases it; the engine treats `http(s)` specially (range checks) |
| userinfo | login, rarely used today | `DownloadRequest::username/password` instead |
| host | the server's name, resolved to an IP address by DNS | |
| port | TCP port; default 80 for http, 443 for https | |
| path | which resource on that server; `/` separates levels | the last segment is the default file name (`fileNameFromUrl`) |
| query | `key=value` pairs after `?`, joined by `&` | sites put **access tokens and expiry times** here — this is why `stableMediaId` strips it |
| fragment | after `#`; never sent to the server, only for the browser | ignored |

Characters that would be ambiguous (space, `?`, `#`, non-ASCII) are *percent-encoded*: a
space becomes `%20`, `è` becomes `%C3%A8` (its UTF-8 bytes). `percentDecode` undoes that
when a URL segment becomes a file name.

**Relative URLs.** Inside an HLS playlist served from
`https://h/v/index.m3u8`, a line `seg/3.ts` means `https://h/v/seg/3.ts`, `../k.bin` means
`https://h/k.bin`, `/x.ts` means `https://h/x.ts`. The rules are RFC 3986; fdl lets libcurl's
URL parser apply them (`resolveUrl` in `Hls.cpp`, via `curl_url_set` twice).

**Why URLs "expire".** A URL is just text; whether the server answers depends on what it
checks. Streaming sites sign their URLs: the query carries a token that is a hash of the
path, an expiry time and often your IP, computed with a secret only the site knows. The
CDN recomputes the hash and refuses (HTTP 403) when it doesn't match or the time has passed
— even if the visible `expires=` says otherwise (the server may use a shorter internal
limit). Only the site's page can produce new tokens, which is why fdl must get fresh links
from the browser (see `MainWindow::continueMediaDownload`).

## 2. What happens on the network for one download

Fetching `https://cdn.example.com/big.zip` involves four layers, each with its own round trips:

1. **DNS** — the host name is turned into IP addresses (`cdn.example.com → 203.0.113.7`).
   One UDP round trip to a resolver, usually cached afterwards.
2. **TCP** — a reliable byte stream to `203.0.113.7:443` is opened with a three-way
   handshake (SYN, SYN-ACK, ACK): one round trip. TCP delivers bytes in order and
   retransmits lost packets. The *receive window* tells the sender how much it may send
   before waiting for acknowledgements: if the receiver stops reading, the window fills
   and the **sender stops** — this is how "pausing" a download works (back-pressure).
3. **TLS** (only `https`) — encryption on top of TCP. The handshake agrees on keys and
   checks the server's certificate: one or two more round trips. A *session ticket* from
   an earlier connection allows a shorter resumed handshake. Data then flows in *records*
   of at most 16 KiB, each encrypted separately.
4. **HTTP** — the client sends a text request, the server answers with a status line,
   headers, and the body.

```
GET /big.zip HTTP/1.1                         HTTP/1.1 206 Partial Content
Host: cdn.example.com                         Content-Type: application/zip
User-Agent: fdl/0.1                           Content-Length: 1048576
Range: bytes=1048576-2097151          →       Content-Range: bytes 1048576-2097151/734003200
Referer: https://site.example/page    ←       Accept-Ranges: bytes
Cookie: session=…                             ETag: "5f3a-2bc0000"
                                              Last-Modified: Tue, 20 Oct 2026 08:00:00 GMT

                                              <1 MiB of the file, bytes 1048576…2097151>
```

Status codes fdl cares about:

| Code | Meaning | What fdl does |
|------|---------|---------------|
| 200 OK | the whole resource follows | fine for a full download; for a range request it means "ranges ignored" → `rangeRejected` |
| 206 Partial Content | the requested range follows | normal for segments |
| 301/302/307/308 | moved, look at `Location:` | libcurl follows (`CURLOPT_FOLLOWLOCATION`, up to 20 hops); `effectiveUrl` is the final one |
| 403 Forbidden, 410 Gone | not allowed (expired token, wrong Referer/cookie) | fail now (retrying won't help); a `MediaJob` fetches fresh links |
| 404 Not Found | no such resource | fail now |
| 416 Range Not Satisfiable | range outside the file | fails (should not happen after a correct probe) |
| 429 Too Many Requests, 503 Service Unavailable | "busy, try later" | retry with back-off, tell the connection controller to shed connections |
| 5xx | server error | retry with back-off |

Headers fdl reads or sends:

| Header | Direction | Use |
|--------|-----------|-----|
| `Range: bytes=A-B` | request | ask for bytes A…B (inclusive) |
| `Content-Range: bytes A-B/TOTAL` | response | confirms the range and gives the total size |
| `Content-Length` | response | body size; for HEAD, the file size |
| `Accept-Ranges: bytes` | response | the server says it supports ranges (some support them without saying so) |
| `ETag`, `Last-Modified` | response | version of the file; compared on resume so a changed file isn't stitched together from two versions |
| `Content-Disposition: attachment; filename="x.zip"` | response | the file name the server suggests |
| `User-Agent`, `Referer`, `Cookie` | request | who is asking, from which page, with which session; sites check these |
| `Content-Encoding` | response | compression; fdl asks for none (`CURLOPT_ACCEPT_ENCODING = nullptr`), because byte ranges must address the raw bytes |

**HEAD** is a GET without a body: just the headers. fdl uses it to learn size and
capabilities before downloading (the *probe*).

## 3. Why several connections are faster, and when they aren't

One TCP connection's speed is limited by the round-trip time and the window (roughly
`window / RTT`), by packet loss (TCP slows down on every loss), and — very often — by the
server, which throttles each connection (one streaming CDN measured: ~0.12–0.3 MB/s per connection).

With byte ranges, a file can be split into *segments* fetched over separate connections at
the same time; their speeds add up. That is the whole trick of IDM-style download managers.

It stops working when:

- the server doesn't support ranges (then only one connection makes sense);
- your own line is the bottleneck;
- the server limits connections per client: past that, it answers 503 or 429, and pushing
  harder makes everything *slower* (measured: 24–28 connections were slower than 16).

That is why fdl adapts the connection count instead of using a fixed number (section 14).

## 4. Connection reuse, HTTP/1.1 and HTTP/2

Opening a connection costs one round trip for TCP plus one or two for TLS. **Keep-alive**:
after a response, the connection stays open and the next request to the same host reuses it.
libcurl keeps a *connection cache*: when a transfer finishes, its connection waits there,
and the next transfer to the same host:port takes it instead of opening a new one.

- **HTTP/1.1**: one request at a time per connection. N parallel requests need N connections.
- **HTTP/2**: many requests ("streams") interleaved over one connection. libcurl uses
  HTTP/2 for `https` when the server offers it and, by default, **multiplexes** parallel
  transfers to the same host over a single connection. Consequence for a download manager:
  on an HTTP/2 server, "16 connections" may be 16 streams over 1 TCP connection — fine for
  latency, but no help against per-connection throttling. (that CDN is HTTP/1.1;
  Google's is HTTP/2. ROADMAP P7.)

## 5. HLS in one page

HLS (HTTP Live Streaming) cuts a video into short files (*fragments* / *segments*, 2–10 s
each) and lists them in a text *playlist* (`.m3u8`):

```
#EXTM3U                                            ← it's a playlist
#EXT-X-TARGETDURATION:8
#EXT-X-MEDIA-SEQUENCE:0                            ← number of the first fragment
#EXT-X-KEY:METHOD=AES-128,URI="/storage/enc.key",IV=0x43A6…   ← following fragments are encrypted
#EXT-X-MAP:URI="init.mp4"                          ← (fMP4 only) header to put before the fragments
#EXTINF:8.008,                                     ← next fragment lasts 8.008 s
https://cdn/…/0000.ts?token=…                      ← the fragment
#EXTINF:8.008,
https://cdn/…/0001.ts?token=…
…
#EXT-X-ENDLIST                                     ← finished (no ENDLIST = live, still growing)
```

- A **master playlist** lists *variants* (qualities, `#EXT-X-STREAM-INF:BANDWIDTH=…`) and
  sometimes separate audio/subtitle playlists (`#EXT-X-MEDIA:TYPE=AUDIO,…`); each points
  to a **media playlist** like the one above.
- **Byte ranges** (`#EXT-X-BYTERANGE:len@offset`) let fragments be pieces of one big file.
- **AES-128** encryption: each fragment is AES-CBC encrypted with a 16-byte key fetched
  from the key URI; the IV is given or derived from the fragment's sequence number.
  (DRM schemes like SAMPLE-AES/FairPlay are refused.)
- Joining the fragments **in order** gives a playable MPEG-TS (or fMP4 with the init
  section first). A missing fragment = a gap = audio/video desync. fdl never skips one.

## 6. libcurl, the library that does the networking

libcurl implements DNS, TCP, TLS, HTTP/1.1, HTTP/2, FTP, redirects, cookies, proxies, … fdl
uses two of its interfaces.

### The easy interface: one transfer

A `CURL*` ("easy handle") describes one transfer. You set options, then run it:

```cpp
CURL* h = curl_easy_init();
curl_easy_setopt(h, CURLOPT_URL, "https://…");
curl_easy_setopt(h, CURLOPT_RANGE, "0-1023");              // → "Range: bytes=0-1023"
curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, onData);        // called with each piece of body
curl_easy_setopt(h, CURLOPT_WRITEDATA, myContext);         // passed to onData
CURLcode rc = curl_easy_perform(h);                        // BLOCKS until done
curl_easy_cleanup(h);
```

`curl_easy_perform` blocks the calling thread for the whole transfer. fdl uses it only on
helper threads: the probe (`Probe.cpp`) and HLS playlist/key loading (`Hls.cpp`, `get()`).

### The multi interface: many transfers on one thread

A `CURLM*` ("multi handle") drives any number of easy handles together, without blocking:

```cpp
CURLM* m = curl_multi_init();
curl_multi_add_handle(m, h1);  curl_multi_add_handle(m, h2);  // start transfers
for (;;) {
    int running;
    curl_multi_perform(m, &running);   // do whatever I/O is possible right now, never waits
    while (CURLMsg* msg = curl_multi_info_read(m, &left))     // transfers that finished
        if (msg->msg == CURLMSG_DONE) handleDone(msg->easy_handle, msg->data.result);
    curl_multi_poll(m, nullptr, 0, 100, nullptr);  // sleep until a socket is ready (≤100 ms)
}
```

- `curl_multi_perform` reads from every socket that has data and **calls the write
  callbacks right there, on the calling thread**. Everything happens on one thread.
- `curl_multi_poll` sleeps until a socket is ready, the timeout passes, or another thread
  calls `curl_multi_wakeup(m)` (thread-safe) — that is how other threads "ring the bell".
- `curl_multi_info_read` reports finished transfers with a `CURLcode` (`CURLE_OK`, or e.g.
  `CURLE_HTTP_RETURNED_ERROR` because fdl sets `CURLOPT_FAILONERROR`, `CURLE_COULDNT_CONNECT`,
  `CURLE_OPERATION_TIMEDOUT`, `CURLE_WRITE_ERROR` if the write callback refused data…).
- The multi handle owns the **connection cache** and a **DNS cache**: removing a finished
  easy handle leaves its connection there for the next transfer to the same host.
- `CURLMOPT_MAX_HOST_CONNECTIONS = 0` (set in `Engine::Engine`): no libcurl-side limit per
  host; fdl decides how many transfers to run.

### The write callback contract

```cpp
size_t onData(char* data, size_t size, size_t nmemb, void* userdata);  // bytes = size * nmemb
```

The return value tells libcurl what happened:

| Return | Meaning |
|--------|---------|
| `size * nmemb` | all bytes consumed |
| anything smaller (fdl uses 0) | error: the transfer ends with `CURLE_WRITE_ERROR` (fdl uses this deliberately to stop a connection at a segment's new end) |
| `CURL_WRITEFUNC_PAUSE` | "not now": libcurl keeps the bytes, stops reading the socket (so TCP back-pressure reaches the server) and **delivers the same bytes again** after `curl_easy_pause(h, CURLPAUSE_CONT)` |

Pieces are at most `CURLOPT_BUFFERSIZE` bytes (fdl: 256 KiB). Over TLS they're typically
≤16 KiB (one TLS record); from localhost they can be the full 256 KiB.

### Other libcurl facts that matter here

- `CURLOPT_PRIVATE` stores a pointer in the handle; fdl keeps its `Conn*` there to find
  its own state when `curl_multi_info_read` reports a handle.
- Name resolution is *asynchronous*: this libcurl build uses its **threaded resolver**,
  so a DNS lookup that isn't cached runs on a short-lived thread created by libcurl.
- `curl_easy_reset` clears options but keeps the handle's TLS session cache and DNS cache
  (fdl reuses reset handles, `idleHandles`).
- `CURLOPT_LOW_SPEED_LIMIT/TIME = 1 byte/s for 60 s`: a stalled connection is aborted
  (`CURLE_OPERATION_TIMEDOUT`) and retried by fdl. `CURLOPT_CONNECTTIMEOUT = 30 s`.
- `CURLOPT_NOSIGNAL = 1`: no signals (needed with threads).
- `curl_global_init` must run once per process before anything else (`ensureCurlInit`,
  `std::call_once`).

All shared options are set in one place: `applyCommonOptions()` in `Probe.cpp`.

---

# Part II — The engine

## 7. The big picture

```
 GUI thread / CLI main thread                    helper threads (detached, short-lived)
 ───────────────────────────                     ──────────────────────────────────────
 Engine::add/pause/resume/remove/setSettings     probe()          (one per plain download start)
   │ d->post(lambda) ─┐                          fetchHls()       (one per HLS download start)
   │                  │ cmdMutex                 fileDigest()     (one per checksum check)
   ▼                  ▼                          extractArchive() (one per extraction, + zip pool)
 Engine::snapshot()  commands deque                │ fill a shared Job object, set done,
   │ infoMutex          │                          │ waker->wake()
   ▼                    ▼                          ▼
 infos map  ◄── emit ── WORKER THREAD (Impl::run) ──── curl multi handle ── sockets ── network
                        │  owns: tasks, Conn, Limiter, idleHandles, ioWaiting
                        │  calls libcurl → writeCb (network data)
                        │  every byte for disk ──► IoQueue::write(lane = download id)
 event callback ◄───────┘                                   │ IoQueue::m_
 (runs on the worker)                                       ▼
                                          4 I/O THREADS (IoQueue::run): pwrite, sidecars,
                                          HLS parking/appending, final rename
                                          → post(onFinished) back to the worker
```

Rules that hold everywhere:

1. **One worker thread owns all download state** (`Impl::tasks`, every `Task`, every `Conn`,
   the limiter). Nothing else reads or writes it. So the engine needs no locks around its
   state; other threads talk to it only through `post()` (a command queue).
2. **Public methods never block** on network or disk: they post a command and return.
3. **Network I/O happens only on the worker** (via libcurl's multi handle), except the
   blocking requests on helper threads (probe, playlists, keys).
4. **Disk writes for transfers happen only on I/O threads** (`IoQueue`), in per-download
   order. The worker still does a few small synchronous file-system operations while
   preparing a download (section 23).

## 8. The data structures

### `Engine` / `Engine::Impl` (the pimpl)

`Engine` is a thin facade; `Engine::Impl` holds everything:

| Member | Type | What it is | Touched by |
|--------|------|-----------|------------|
| `settings` | `Settings` | copy of the user settings | worker (updated via `setSettings` command) |
| `multi` | `CURLM*` | the libcurl multi handle | worker; `curl_multi_wakeup` from any thread |
| `waker` | `shared_ptr<Waker>` | lets helper/I/O threads wake the worker safely | all; own mutex |
| `idleHandles` | `vector<CURL*>` | reset easy handles for reuse (≤64) | worker |
| `limiter` | `Limiter` | global speed limit token bucket | worker |
| `io` | `unique_ptr<IoQueue>` | the disk queue + its 4 threads | worker (enqueue), I/O threads |
| `ioWaiting` | `vector<Conn*>` | connections paused because their disk lane is full | worker |
| `tasks` | `map<DownloadId, unique_ptr<Task>>` | all downloads, ordered by id (= queue order) | worker |
| `worker` | `std::thread` | the worker | — |
| `stop` | `atomic<bool>` | shutdown flag | caller → worker |
| `nextId` | `atomic<DownloadId>` | id allocator for `add()` | callers |
| `commands` + `cmdMutex` | `deque<function<void()>>` | the command queue | any thread posts; worker drains |
| `infos` + `infoMutex` | `map<DownloadId, DownloadInfo>` | last snapshot of each download | worker writes; `snapshot()` reads |
| `eventFn` | `std::function` | the user's event callback | set under `infoMutex`; called by worker |

### `Task` — one download

| Field group | Fields | Notes |
|-------------|--------|-------|
| identity | `req` (`DownloadRequest`: URL, folder, name, headers, cookies, protocol, checksum, resume key…) | copied in at `add()` |
| state | `state`, `error`, `finishing`, `dirty` | see the state machine (§9) |
| probe | `probeJob`, `info` (`ProbeResult`), `prepared`, `http` | |
| files | `finalPath`, `partPath` (`.part`), `sidecarPath` (`.fdl.json`), `file` (`shared_ptr<File>`), `ioFailed` (`shared_ptr<atomic<bool>>`) | `file`/`ioFailed` are shared with queued I/O jobs |
| segments | `segs`, `conns`, `retries`, `retryAt`, `segMeters` | parallel vectors, one entry per segment (or per HLS entry) |
| speed | `meter` (5 s window), `speed`, `lastEvent`, `lastFlush` | |
| adaptive | `ctl` (`ConnectionController`), `ctlStart`, `lastControl`, `ctlBytes`, `ctlErrors`, `maxConns` | |
| HLS | `hlsJob`, `hls` (`HlsState`) | only for `protocol == "hls"` |
| post-processing | `verifyJob`, `extractJob`, `extract` (`ExtractInfo`, shown as a phase), `extractMeter` | |
| shared pointers | `limiter`, `io`, `ioWaiting` | point into `Impl` (needed by the free `writeCb`) |

### `Conn` — one HTTP request in flight

`task`, `seg` (index of its segment/entry), `h` (`CURL*`), `hdrs` (`curl_slist*` of extra
headers), flags (`statusChecked`, `rangeRejected`, `throttled`, `ioWait`), `reqEnd` (last
byte asked for), `buf` (HLS: the fragment body), `err[CURL_ERROR_SIZE]` (libcurl's error text).
Allocated with `new` in `newConn`, freed in `freeConn`. Its pointer is stored in the easy
handle (`CURLOPT_PRIVATE`) and passed to `writeCb` (`CURLOPT_WRITEDATA`).

### `Segment`

`{start, end, downloaded}`: bytes `start…end` of the file; `downloaded` from `start`.
`offset() = start + downloaded` is where the next byte goes; `end = -1` means "unknown,
until EOF". `complete()` once `offset() > end`.

### Job objects for helper threads

`ProbeJob`, `HlsJob`, `VerifyJob`, `ExtractJob`: heap objects held by a `shared_ptr` in the
`Task` *and* in the helper thread's lambda. The helper fills the result, sets an atomic
`done`, and wakes the worker; the worker's `tick` sees `done` and takes the result. If the
download is removed meanwhile, the task drops its pointer and the helper finishes into an
object nobody reads (cancel flags make verification/extraction stop early).

### Ownership and lifetimes

```
Engine ─owns─► Impl ─owns─► tasks ─owns─► Task ─owns─► Conn* (raw, via conns[])
                 │                          │            └─ CURL* (back to idleHandles or freed)
                 │                          ├─shares─► File, ioFailed ◄─shares─ queued I/O jobs
                 │                          └─shares─► ProbeJob/HlsJob/VerifyJob/ExtractJob ◄─shares─ helper thread
                 ├─owns─► IoQueue ─owns─► 4 threads, lanes
                 └─shares─► Waker ◄─shares─ helper threads, IoQueue's drained callback
```

The `shared_ptr`s are what make it safe to remove a download while a helper thread or a
queued write still references its data.

## 9. The lifecycle of a download

```
            add()                    startQueued(): a slot is free
  (paused) ───────► Queued ───────────────────────────────► Probing
                      ▲                                        │ probe/fetchHls on a helper thread
         resume()     │                                        ▼
  Paused ─────────────┘          tick(): job done → prepare()/prepareHls()
    ▲                                                          │
    │ pause() / schedule window closes (→ Queued)              ▼
    └──────────────────────────────────────────────────── Downloading
                                                               │ all segments complete
                                                               ▼
                                                   finish(): finishing=true,
                                                   rename queued on the I/O lane
                                                               │ onFinished()
                                          checksum? ───────────┼──────── archive + autoExtract?
                                              ▼                │                 ▼
                                   Extracting (phase           │          Extracting
                                   "Verifying checksum")       │          (extractArchive)
                                              │ match          ▼                 │
                                              └──────────► Completed ◄───────────┘
  Failed ◄── any error (probe, HTTP 4xx, retries exhausted, disk, decrypt, checksum)
     │ resume(): retries reset; non-resumable files restart from scratch
     └──────► Queued
```

`State` values (`Download.hpp`): `Queued, Probing, Downloading, Paused, Completed, Failed,
Extracting` (the order is persisted; don't reorder).

## 10. The worker loop, one iteration (`Impl::run`)

Every iteration does, in order:

1. **Commands.** Swap the `commands` deque out under `cmdMutex` (O(1)), then run each
   command (`cmdAdd`, `cmdPause`, `cmdResume`, `cmdRemove`, settings changes, and
   `onFinished` reports from I/O threads).
2. **Limiter refill.** `limiter.refill(now)`; if tokens are positive, un-pause every
   connection in `limiter.throttled` (`curl_easy_pause(CONT)` — libcurl may immediately
   call `writeCb` again from inside that call).
3. **Disk back-pressure.** For each connection in `ioWaiting` whose lane has room again
   (`io->hasRoom(lane)` — takes the IoQueue mutex), un-pause it.
4. **Network.** `curl_multi_perform`: libcurl reads every ready socket and calls `writeCb`
   for each piece of data, *on this thread*. This is where the bytes arrive.
5. **Finished transfers.** For each `CURLMSG_DONE`, find the `Conn` via `CURLINFO_PRIVATE`
   and call `onConnDone` (or `onHlsConnDone`).
6. **Per-download housekeeping.** `tick(task)` for every task: pick up finished helper
   jobs, sample speed, run the connection controller every 2 s, `fill()` (start
   connections), flush the sidecar every 1 s, emit an event every 250 ms or when dirty.
7. **Queue.** `startQueued()`: start queued downloads while fewer than `maxConcurrent` are
   active; outside the schedule window, send running ones back to `Queued`.
8. **Sleep.** `curl_multi_poll(…, limiter.waitMs())`: until a socket is ready, a wake-up
   arrives, or the timeout (100 ms; shorter when paused connections await tokens).

A busy download wakes the loop for every batch of socket data (often thousands of times per
second); an idle engine wakes 10×/s.

## 11. Commands and thread safety (`Engine` public API)

| Method | Thread | What it does |
|--------|--------|--------------|
| `add(req)` | any | assigns an id (`nextId`, atomic CAS if the caller supplies one), posts `cmdAdd`; returns at once |
| `pause(id)`, `resume(id)`, `remove(id, deleteFiles)` | any | post `cmdPause` / `cmdResume` / `cmdRemove` |
| `setSettings`, `setSpeedLimit` | any | post a lambda that replaces settings / limiter rate |
| `onEvent(fn)` | any | sets the callback under `infoMutex` |
| `snapshot()` | any | copies `infos` under `infoMutex` |
| `shutdown()` | owner | stops the worker, drains the disk queue (see §21) |

`post()` pushes a `std::function` (heap-allocated if the lambda's captures don't fit the
small-buffer, e.g. `cmdAdd` captures a whole `DownloadRequest`) and calls
`curl_multi_wakeup`. Commands run in posting order.

**Events.** `emit(task)` builds a `DownloadInfo` snapshot (URL, path, state, sizes, speed,
ETA, per-segment progress, connection info, extraction phase), stores a copy in `infos`
under `infoMutex`, and calls the user callback **on the worker thread**. The callback must
be quick and must not call back into the engine synchronously. The GUI re-posts it to the
Qt thread (`QMetaObject::invokeMethod`, queued); the CLI copies it under its own mutex and
notifies a condition variable.

## 12. A plain (segmented) download, step by step

### 12.1 Probe (helper thread, `probe()` in `Probe.cpp`)

1. `HEAD` the URL (blocking `curl_easy_perform` with `CURLOPT_NOBODY`). Header callback
   `onHeader` collects `Content-Disposition`, `Content-Type`, `ETag`, `Last-Modified`,
   `Accept-Ranges`, `Content-Range`; it resets on each new `HTTP/` status line (redirects).
2. If HEAD failed or didn't promise ranges: `GET` with `Range: bytes=0-0`. A `206` with
   `Content-Range: bytes 0-0/TOTAL` proves range support and gives the size. The body
   callback aborts if more than 1 byte arrives (some servers ignore the range and start
   sending the whole file).
3. Result `ProbeResult`: `ok`, `effectiveUrl` (after redirects), `size` (-1 unknown),
   `resumable`, `fileName` (Content-Disposition → URL → "download"), `contentType`,
   `etag`, `lastModified`.

Cost: 1–2 round trips plus connection setup; a fresh thread and two easy handles that are
not reused (they don't go to `idleHandles`, and their connections don't go to the multi's
cache — the transfer that follows opens new ones).

### 12.2 Prepare (worker, `prepare()`)

1. Choose the name (request → probe) and folder (request → category folder), create the
   folder (synchronous `create_directories`).
2. If `<name>.fdl.json` exists and matches (same resume key, size, ETag/Last-Modified,
   sane segments), **resume**: load its segment table (`tryLoadSidecar`).
3. Otherwise pick a free name (`pickFreePath`: `x.zip`, `x (1).zip`, … — checks the file,
   its `.part` and `.fdl.json`), lay out segments:
   - known size + ranges: `splitInitial(size, maxConns, 256 KiB)` → equal segments;
   - otherwise one open segment `{0, -1}` (single connection).
4. Open `<name>.part` (a fresh `File`), and for a new download truncate it and
   **preallocate** the full size (`fallocate` on Linux — fails at once on a full disk).
5. Reset the connection controller, queue a sidecar write, state → `Downloading`, `fill()`.

### 12.3 Filling connections (`fill()` and `startConn()`)

```
limit = min(ctl.target(), maxConns)          (1 if no ranges/unknown size)
1. every idle, incomplete segment whose retry time has come → startConn
2. while active < limit: split the largest *active* segment in half (splitLargest,
   ≥ 2×256 KiB remaining) → new segment → startConn on it
```

**Dynamic splitting** is what keeps all connections busy to the end: a fast connection
that finishes its segment takes half of the largest remaining one. The connection that was
on that segment notices in `writeCb` that its segment's `end` moved and stops at the new
end (returns 0 → `CURLE_WRITE_ERROR`, which `onConnDone` treats as "segment complete").

`startConn` takes a handle (`newConn`: from `idleHandles` or `curl_easy_init`), applies
the common options and URL, sets `CURLOPT_RANGE` to `offset-end` (or `offset-` for an
open end; capped by `maxRequestSize` for YouTube-style throttling), stores the `Conn` in
`conns[i]` and adds the handle to the multi.

### 12.4 Receiving data (`writeCb`, worker thread — the hottest code)

For each piece of body data:

1. **Speed limit**: if the limiter is on and out of tokens → remember the connection in
   `limiter.throttled`, return `CURL_WRITEFUNC_PAUSE`.
2. **First piece**: check the HTTP status: a `200` (not `206`) to a range request at a
   non-zero offset means the server ignored the range → `rangeRejected`, return 0.
3. Clip to the segment's current end (it may have been split).
4. **Queue the bytes**: `io->write(lane = download id, file, offset, data, len)`. This
   copies the bytes into the lane's current 1 MiB block (section 16). If the lane is over
   its budget → remember the connection in `ioWaiting`, return `CURL_WRITEFUNC_PAUSE`.
5. Advance `segment.downloaded`, take tokens, return the length (or 0 to stop at a split).

Note: `downloaded` advances when the bytes are *queued*, not when they're on disk. The
sidecar is queued in the same lane after them, so it is only written once they are (§16).

### 12.5 A connection ends (`onConnDone`)

| Situation | Action |
|-----------|--------|
| segment complete (including stopped at a split) | reset retries, `fill()` (may finish the download) |
| request chunk done (`maxRequestSize`) | `fill()` → next request for the same segment |
| HTTP 4xx except 408/429 | `fail()` — retrying won't help (expired link, forbidden, gone) |
| range rejected | restart with one connection from byte 0, `resumable = false` |
| 429/503/connect/recv/send errors | count as push-back for the controller (`ctlErrors`) |
| other errors | retry this segment after `min(30 s, 2^retries)`; give up after 8 tries (32 for 429/503) |

### 12.6 Finishing (`finish()` → I/O lane → `onFinished()`)

`finish` stops connections, sets `finishing`, and queues on the download's lane: truncate
to the exact size, close, rename `.part` → final (or a free name if the final name was
taken meanwhile), delete the sidecar. Because the lane is ordered, this runs after the last
data write. The I/O thread then posts `onFinished(id, finalPath, error)` to the worker,
which continues with checksum verification, extraction, or `Completed`.

### 12.7 The sidecar (`<name>.fdl.json`) and crash safety

```json
{"version":1, "url":"…", "key":"<resume key>", "effectiveUrl":"…", "size":734003200,
 "etag":"…", "lastModified":"…", "resumable":true,
 "segments":[[0,183500799,183500800],[183500800,367001599,120000000], …]}
```

Written about once a second (`tick`), on pause, failure, removal and shutdown — always
through the download's I/O lane, as a temp file + rename, so it is never half-written and
never claims data that isn't written yet. If a write failed, later sidecar writes in the
lane are skipped (`ioFailed`). After a crash, a resume continues from the last sidecar;
data written after it is simply downloaded again.

## 13. An HLS download, step by step

### 13.1 Loading the playlist (helper thread, `fetchHls()` in `Hls.cpp`)

1. GET the playlist (blocking; retried up to 5× with 1, 2, 4, 8, 16 s pauses on 429/5xx
   and network errors). Parse it (`parseHlsPlaylist`): tags → entries, keys, variants.
2. A master playlist: take the highest-`BANDWIDTH` variant (refused if its audio is a
   separate playlist — that case goes through the GUI's `MediaJob`), fetch and parse it.
3. Refuse live playlists (no `#EXT-X-ENDLIST`) and DRM.
4. Fetch every AES key (must be 16 bytes).
5. Result `HlsStream`: the entry list (URL, byte range, key index, IV, duration), keys,
   and the variant's bandwidth.

### 13.2 Preparing (worker, `prepareHls()`)

Name (request → `<playlist>.ts`/`.mp4`), folder, paths; `<name>.fdlfrags/` is the folder
for fragments that arrive out of order. Resume: the HLS sidecar
`{"hls":true,"entries":N,"appended":K,"bytes":B}` means "the first K entries are in `.part`,
B bytes" → truncate `.part` to B (cuts a half-appended entry), then scan `.fdlfrags/` for
fragments already parked. One `Conn`/retry slot per entry (`conns.assign(N)`).

### 13.3 Fetching (`fillHls()`, `writeCb`, `onHlsConnDone()`)

- Up to `min(ctl.target(), maxConns)` fragments in flight, lowest index first, but none
  started while the download's disk lane is over its low-water mark.
- A fragment's body accumulates in `Conn::buf` (memory). A byte-range entry answered with
  `200` (whole file) is refused (`rangeRejected`).
- Done: decrypt if needed (`aes128Decrypt`, OpenSSL AES-NI; allocates an output buffer the
  size of the fragment) → `storeEntry`.
- Errors: same policy as segments; a fragment is **never skipped** — exhausting its retries
  fails the download.

### 13.4 Storing in order (`storeEntry`, `appendParked`)

The worker decides where each fragment goes; the I/O lane does the writing, in order:

```
fragment k arrives
 ├─ k == appended (next in line): queue write(.part, offset = appendedBytes); appended++
 │   └─ then: while fragment `appended` is parked: queue "copy parked file → .part"; appended++
 └─ k > appended: queue writeFile(.fdlfrags/k)   (temp file + rename)
```

Parked files that have been appended are deleted after the next sidecar write (they're
listed in `appendedFiles`), so a crash never loses a fragment that the sidecar doesn't
cover. Finished: the same `finish()` as plain downloads, plus removing `.fdlfrags/`.

### 13.5 Progress for HLS (`hlsProgress`)

Sizes are unknown until fragments arrive, so the total is estimated: measured bytes per
second of media × total duration, blended with a bitrate hint (`expectedSize` from yt-dlp,
or the master playlist's `BANDWIDTH`) that dominates early and fades as more is fetched.
The entries are laid out on that scale as `Segment`s (finished runs merged) for the
progress bar.

## 14. The adaptive connection controller (`ConnectionController.hpp`)

How many connections to use is decided like TCP decides how much to send (CUBIC):

- **State**: `cwnd_` (current allowed connections, real number; `target()` rounds it),
  `max_`, `wmax_` (the count where the last trouble happened), `k_`, `epoch_`, `slowStart_`,
  `flat_`, `lastSpeed_`.
- **Input** every 2 s (`tick` → `update(speed, errors, active, now)`): the throughput over
  the interval, the number of push-back errors (429/503, connection failures), how many
  connections were busy.
- **Slow start**: while all allowed connections are busy and speed grew ≥5 %, double
  `cwnd_`. Two flat intervals in a row → halve and switch to CUBIC (one flat interval may
  be noise). Reaching `max_` → CUBIC with `wmax_ = max_`.
- **Errors** (any push-back in the interval): `cwnd_ ×= 0.7` (`kBetaError`), remember
  `wmax_`, restart the CUBIC epoch.
- **CUBIC growth** (busy and not flat): `W(t) = 0.4·(t − K)³ + wmax_` with
  `K = ∛((wmax_ − cwnd_)/0.4)` — fast recovery towards `wmax_`, flat near it, then
  cautious probing beyond. Two flat busy intervals → `×0.85` (`kBetaPlateau`).
- Growth only when all allowed connections are busy (like TCP growing only when it is
  limited by its window).
- Starts at `min(4, maxConns)` (`resetControl`), or fixed at `maxConns` with "adaptive"
  turned off. One controller **per download**; downloads to the same host don't coordinate
  (ROADMAP P5).

## 15. The speed limiter (`Limiter`)

A global token bucket (all downloads share it): `refill` adds `rate × elapsed` tokens
(capped at 0.1 s worth); every byte delivered costs a token; tokens may go negative (one
chunk of debt) so a chunk is never stuck forever. Out of tokens → `writeCb` pauses the
connection (`CURL_WRITEFUNC_PAUSE`, TCP back-pressure reaches the server); the loop
un-pauses all throttled connections when tokens are positive again, sleeping until then
(`waitMs`: time until 5 ms worth of the rate or 64 KiB is available). HLS fragments go
through the same limiter.

## 16. The disk queue (`IoQueue.hpp/.cpp`)

### What problem it solves

`curl_multi_perform` calls `writeCb` on the worker thread. If `writeCb` wrote to disk itself
(`pwrite`), a slow disk would stall the worker, and with it **every** download, even ones to
a fast disk. Measured with a simulated 10 MB/s disk (`tests/slowdisk.py`): a 128 MiB download to a fast
disk took 14.7 s (as long as the slow one) before; 0.26 s with the queue.

### How it works

- **Lanes**: one per download (`lane = download id`). Within a lane, jobs run strictly in the
  order they were queued. Different lanes run in parallel on **4 I/O threads**.
- **Jobs**: a write (`file`, `offset`, bytes), a whole-file write (temp file + rename:
  sidecars, parked fragments), or any function (`post`: appends, renames, deletions).
- **Blocks**: a write that continues the newest queued write of the same lane and file is
  appended to it, up to 1 MiB, instead of becoming a job of its own: each received byte is
  copied exactly once, allocations happen per MiB instead of per chunk, and the disk sees
  1 MiB writes. (A job that a thread has taken is never extended — threads remove a job from
  the lane before working on it.)
- **Budget and back-pressure**: each lane may hold 32 MiB of queued data. A write that would
  exceed it is refused (`write` returns false; an empty lane accepts anything) — the worker
  pauses that connection. When the lane drains below 16 MiB, the I/O thread calls the
  `drained` callback (`waker->wake()`), and the worker un-pauses the lane's connections.
  `force = true` skips the check for data that is already in memory (HLS fragments); HLS
  instead stops *starting* fragments while its lane is full.
- **Failure**: a job carries the download's `ioFailed` flag. A failed write sets it; later
  jobs carrying the same flag are skipped (so a sidecar is never written after a lost
  write). The worker sees the flag in `tick` and fails the download. A resume gets a new
  flag (and a new `File` when re-prepared), so stale jobs stay skipped.
- **Threads and the lane state machine**: a lane with work and no thread on it is in the
  `ready_` deque; a thread takes it (`busy = true`), runs one job without holding the
  mutex, then re-queues the lane if more work is waiting. Empty idle lanes are erased.

### Ordering guarantees the engine relies on

| Guarantee | Relied on by |
|-----------|--------------|
| a sidecar is written after the data it describes | crash-safe resume |
| the rename happens after the last write | `finish()` |
| a parked fragment is written before it is appended | `storeEntry`/`appendParked` |
| deleting files happens after queued writes (which would otherwise recreate them) | `cmdRemove` |
| parked files are deleted only after a sidecar covering them | `flushSidecar` |

## 17. Checksum verification and extraction

- **Checksum** (`startVerify` → `fileDigest` in `Checksum.cpp` on a detached thread):
  reads the final file in 64 KiB pieces (stack buffer), hashes with OpenSSL EVP, reports
  progress through an atomic counter; the result is a fixed-size `DigestHex` (no heap). The
  download shows as `Extracting` with phase "Verifying checksum". A mismatch fails the
  download and makes it non-prepared, so a resume downloads again (as `name (1).ext`).
- **Extraction** (`startExtract` → `extractArchive` in `Extract.cpp`, detached thread):
  libarchive; zip archives are inflated by a pool of up to 16 threads (entries are
  independent), other formats sequentially. Progress via `ExtractProgress` atomics + a
  mutex-protected current file name.

## 18. Media downloads (where the GUI comes in)

`MediaJob` (GUI) is *not* part of the engine: it turns a video page into several engine
downloads ("parts": video, audio, subtitles) with hidden ids (`MediaJob::partId`), each a
normal plain or HLS download with a `resumeKey` so it resumes even when the URL's token
changes. It merges with ffmpeg afterwards. For the engine these are ordinary tasks.

## 19. Persistence and identities

- **Resume key** (`resumeKey(t)`): the request's `resumeKey` or else the URL. Media keys are
  compared without URL queries (`sameResumeKey`), plain URLs exactly.
- **Download id**: assigned by `add`, also the I/O lane and the key in `tasks`/`infos`.
- The engine itself stores nothing besides `.part`, `.fdl.json` and `.fdlfrags/`; the
  download list lives in the GUI's SQLite store.

## 20. Error handling summary

| Source | Detected in | Result |
|--------|-------------|--------|
| invalid URL, DNS/connect failure in probe | `probe` | `Failed` with libcurl's message |
| HTTP 4xx (not 408/429) | `onConnDone`/`onHlsConnDone` | `Failed` immediately |
| 429/503/network errors | same | retry with back-off, controller sheds connections |
| server ignores ranges | `writeCb` (status check) | plain: restart single-connection; HLS byte-range entry: `Failed` |
| disk full at start | `prepare` (`preallocate`) | `Failed` ("cannot reserve N bytes") before downloading |
| disk write failure later | I/O thread sets `ioFailed` → `tick` | `Failed` ("disk write failed") |
| AES decryption failure | `onHlsConnDone` | `Failed` |
| checksum mismatch | `tickVerify` | `Failed`, file kept, next resume re-downloads |

## 21. Shutdown (`Engine::shutdown`, also called by the destructor)

1. `stop = true`, `curl_multi_wakeup` → the worker leaves its loop.
2. The worker cancels verification/extraction, stops all connections, and queues a final
   sidecar for every active download; `worker.join()`.
3. `io.reset()`: the `IoQueue` destructor lets the I/O threads finish **every queued job**
   (data first, then those sidecars), then joins them.
4. `waker->disable()`: helper threads that are still running (a probe waiting for a slow
   server, an extraction) may finish later; their wake-ups become no-ops.
5. `~Engine`: free pooled easy handles, `curl_multi_cleanup`.

---

# Part III — Performance anatomy

## 22. Every thread

| Thread | Created by | How many / lifetime | Does | Stack / notes |
|--------|-----------|---------------------|------|---------------|
| caller (GUI main / CLI main) | the application | 1, process lifetime | calls the API, receives copies of events | posts commands; never blocks on the engine |
| **worker** | `Engine::Engine` | 1, until `shutdown` | everything in §10: network, callbacks, state, events | owns all state; the only thread calling libcurl's multi API |
| **I/O threads** | `IoQueue` constructor | 4, until `shutdown` | disk writes, sidecars, parking/appending, renames, deletions | idle threads sleep on a condition variable |
| probe | `begin()` | 1 per plain download start, detached, lives for 1–2 HTTP requests (≤ connect timeout 30 s + transfer) | `probe()` | 8 MiB virtual stack (glibc default), touched little |
| playlist | `begin()` (HLS) | 1 per HLS start, detached; up to ~31 s of back-off retries | `fetchHls()` | |
| checksum | `startVerify()` | 1 per verification, detached, file size / disk speed | `fileDigest()` | 64 KiB stack buffer |
| extraction | `startExtract()` | 1 per extraction, detached | `extractArchive()` | zip: + a pool of up to 16 threads (`hardware_concurrency`, capped) |
| DNS resolver | libcurl | 1 per uncached name lookup, short-lived | `getaddrinfo` | libcurl's threaded resolver |

With 3 plain downloads starting at once: worker + 4 I/O + 3 probe threads (+ DNS threads),
then worker + 4 I/O while transferring. Threads are unnamed (all show as `fdl-cli` /
`fdl-gui` in `top -H` and `perf`); naming them (`pthread_setname_np`) would help profiling.

## 23. Work the worker does synchronously (could block it)

Everything else is offloaded, but these run on the worker thread and touch the disk or
take locks:

| Where | What | Typical cost |
|-------|------|--------------|
| `prepare` | `create_directories`, `exists` checks (`tryLoadSidecar`, `pickFreePath`), reading the sidecar, `open`, `ftruncate`, `fallocate` | sub-millisecond; `fallocate` of a huge file on some filesystems can take longer |
| `prepareHls` | the same + `remove_all(.fdlfrags)` of a stale folder, `file_size` per parked fragment on resume | proportional to the number of fragments on a resume |
| `prepare` (empty file) | `std::ofstream` creates it | tiny |
| `tickExtract` | `remove` of the archive after extraction (option) | one unlink |
| `emit` | takes `infoMutex`, calls the user callback | the callback's cost (GUI: a queued copy; CLI: a mutex + notify) |
| `io->write` / `hasRoom` | the IoQueue mutex | see §25 |

## 24. Memory: every major allocation

| What | Size | How often | Where |
|------|------|-----------|-------|
| `Task` | ~1–2 KiB + vectors | per download | `cmdAdd` |
| segment vectors (`segs`, `conns`, `retries`, `retryAt`, `segMeters`) | 5 × N entries; `SpeedMeter` holds a deque of samples (5 s at the tick rate → up to a few hundred × 16 B) | per download; grow on each split | `prepare`, `syncSegState` |
| HLS vectors | per entry: `HlsEntry` (~100 B incl. URL string), `size`, `conns`, `retries`, `retryAt` → ~200 B × entries (0.4 MB for 2000 fragments) | per HLS download | `prepareHls` |
| `Conn` | ~300 B (incl. 256 B error buffer) | per request (per segment / fragment / retry) | `newConn` (`new`) |
| easy handle (`CURL*`) | libcurl internal, several KiB; plus per-connection TLS state (tens of KiB) | per request, but reused from `idleHandles` (≤64) | `newConn` |
| libcurl receive buffer | up to `CURLOPT_BUFFERSIZE` = 256 KiB per active transfer (how libcurl ≥8.x allocates/shares it is version-dependent) | per active transfer | inside libcurl |
| `curl_slist` of extra headers | small | per request | `applyCommonOptions` |
| **HLS fragment buffer** `Conn::buf` | the whole fragment (e.g. 1–4 MiB), grown by appends (reallocations as it doubles) | per fragment in flight → `active × fragment size` (16 × 4 MiB = 64 MiB peak) | `writeCb` |
| AES output buffer | fragment size + 16, zero-filled (`memset` shows in profiles) | per encrypted fragment | `aes128Decrypt` |
| **IoQueue blocks** | 1 MiB each (`reserve`), up to 32 MiB per lane | per MiB of data received | `IoQueue::write` |
| IoQueue jobs for sidecars | the JSON text (~0.2–5 KiB) | ~1/s per download | `flushSidecar` |
| `std::function` commands | heap if captures are large (`cmdAdd` copies the request) | per API call; `onFinished` per download | `post` |
| `DownloadInfo` events | ~0.3 KiB + `segments`/`conns` vectors (copied) + strings | per event: ≤ 4/s per download, plus state changes; copied again into `infos` | `emit` |
| `fill()` temporary vectors (`live`, `map`) | 2 small vectors | **every tick** while splitting is possible | `fill` |
| JSON for sidecars | nlohmann tree + dump string | ~1/s per download | `flushSidecar` |
| helper jobs | `ProbeResult`/`HlsStream` (playlist text + entries) / `VerifyJob` | per start | `begin`, `startVerify` |
| checksum | 64 KiB stack buffer + EVP context | per verification | `fileDigest` |

Measured peak memory of `fdl-cli` (one download, local server): 16 MiB for a 512 MiB file
(mostly IoQueue blocks), 52 MiB for AES HLS with 4 MiB fragments (fragment buffers + AES
output + queued blocks), 15 MiB for 3000 small fragments.

## 25. Contention points (locks and atomics)

| Lock / atomic | Taken by | Frequency | Hold time | Risk |
|---------------|----------|-----------|-----------|------|
| `IoQueue::m_` | worker on **every** `writeCb` (`write`), on `hasRoom` per waiting connection per loop; each I/O thread twice per job | thousands/s during a fast download | short; but `write` copies the chunk (≤256 KiB) **while holding it** | the main contention point: profiles show `pthread_mutex_lock/unlock` ≈ 5–7 % of CPU on a 512 MiB local download |
| `IoQueue::cv_` | notify on a lane becoming ready | once per new block (≈ per MiB) or per job | — | wake-ups of I/O threads |
| `cmdMutex` | any `post` (API calls, `onFinished` from I/O threads); worker swap once per loop | low | O(1) | negligible |
| `infoMutex` | worker in every `emit`; `snapshot()` and `onEvent` callers | ≤4/s per download | copy of one `DownloadInfo` into the map | low; `snapshot()` copies all infos while holding it |
| `Waker::m` | helper threads and the I/O `drained` callback | rare | `curl_multi_wakeup` (a write to an eventfd/pipe) | negligible |
| `ExtractProgress` mutex | extraction threads (current file name), worker in `tickExtract` | per file / per tick | string copy | low |
| atomics: `done`, `cancel`, progress counters, `ioFailed`, `stop`, `nextId` | relaxed or default ordering | per use | — | none in practice |
| libcurl internals | the multi handle is used only by the worker (no lock); `curl_multi_wakeup` is thread-safe | | | |

There are no locks around download state at all — the single-owner design is what keeps
the engine simple and safe.

## 26. Hot paths (measured)

`perf record` of `fdl-cli -n 16` against the local test server (RelWithDebInfo build).
Percentages are of the process's total CPU.

**512 MiB plain file** (CPU-bound on copying; wall 0.54 s, CPU 0.69 s):

| % | Symbol | Why |
|---|--------|-----|
| 64 % | `memmove` | the data moves: kernel → libcurl's buffer → IoQueue block → kernel (`pwrite`) |
| 5–7 % | `pthread_mutex_lock/unlock` | IoQueue mutex per chunk (§25) |
| 2 % | `IoQueue::write` | block bookkeeping |
| 1.5 % | `malloc`/`free` | blocks, jobs |
| 1.4 % | `IoQueue::run` | |

**AES HLS, 120 × 4 MiB** (wall 1.02 s):

| % | Symbol | Why |
|---|--------|-----|
| 54 % | `memmove` | `Conn::buf` growth (reallocate + copy as it doubles), decrypt output, queueing |
| 27 % | `aesni_cbc_encrypt` | AES decryption (hardware-accelerated) |
| 10–12 % | `memset` | `aes128Decrypt` zero-fills its output buffer (`std::string(n, '\0')`) |

**HLS, 3000 × 64 KiB fragments** (wall 2.18 s):

| % | Symbol | Why |
|---|--------|-----|
| 13–14 % | `Engine::Impl::emit` | `hlsProgress` walks **all** entries on every event |
| 8–9 % | `Task::downloaded` | walks all entries and all `conns` (N = 3000) — called from `tick`, `emit`, the controller |
| 6 % | `Engine::Impl::fill` | `activeConns()` counts over all N slots; `fillHls` scans from `appended` |
| 4 % | `HlsPlaylist::duration` | sums all entry durations, recomputed in every `hlsProgress` |
| 4 + 3 % | `formatf`, `dyn_nappend` | libcurl formatting request lines/headers for each new request |
| 1 % | `getenv` | libcurl looks up proxy environment variables per request |

Conclusions for the refactor: copy count and the IoQueue lock dominate big files; buffer
growth and zero-filling dominate encrypted HLS; **O(N) per tick/event** dominates playlists
with many fragments (cache `duration`, keep running totals instead of re-summing).

## 27. Known issues and edge cases (found while documenting)

1. `cmdRemove(…, deleteFiles = true)` while a download is `finishing`: the rename may
   already be queued; the delete job then removes `.part` (already renamed) and not the
   final file, because the state isn't `Completed` yet.
2. The probe's handles and connections are not reused by the transfer that follows (a new
   TCP+TLS setup per download start).
3. `fill()` allocates two temporary vectors on every call while splitting is possible
   (every loop iteration of an active download).
4. `emit` copies the segment and connection vectors twice (into the event and into `infos`).
5. `post()` from the I/O threads to report `onFinished` uses `curl_multi_wakeup` on the
   multi handle: safe because `shutdown()` drains the queue before `curl_multi_cleanup`.
6. A rate-limited download starts ~0.1 s later than an unlimited one (not explained yet).
7. Detached helper threads hold copies of the request, including cookies and passwords,
   until they finish.
8. Writing through the IoQueue costs one extra copy per byte (≈0.5 ms CPU per MiB) — the
   price for not blocking the network thread on the disk.
9. Threads are unnamed.

---

# Part IV — Seams for the refactor

`Engine::Impl` currently mixes these responsibilities (with their main functions):

| Concern | Today in `Engine::Impl` | Natural unit |
|---------|------------------------|--------------|
| command queue & thread ownership | `post`, `run`, `cmd*` | an **executor/reactor**: owns the thread, the command queue, the libcurl multi loop |
| scheduling | `startQueued`, schedule window, `maxConcurrent` | a **scheduler** that decides which tasks run |
| transfer strategy: plain/segmented | `prepare`, `fill`, `startConn`, `writeCb` (segmented part), `onConnDone`, `tryLoadSidecar` | a **Transfer** implementation |
| transfer strategy: HLS | `prepareHls`, `fillHls`, `storeEntry`, `appendParked`, `onHlsConnDone`, `hlsProgress`, `tryLoadHlsSidecar` | another **Transfer** implementation (DASH/torrent would be more) |
| connection management | `newConn`, `addConn`, `freeConn`, `idleHandles`, `stopConns` | a **connection pool** around the multi handle (also the place for per-host budgets, P5/P6) |
| rate limiting | `Limiter`, throttled lists, un-pausing | a **limiter** service shared by transfers |
| adaptive concurrency | `ConnectionController` + `resetControl` + the 2 s sampling in `tick` | per task or per host (**controller** service) |
| disk | `IoQueue`, `ioWaiting`, `ioFailed`, `finish` jobs | already separate; give it a narrower "lane writer" handle per task |
| resume persistence | `flushSidecar`, the sidecar JSON formats | a **resume store** (one codec per transfer type) |
| post-processing | `startVerify/tickVerify`, `startExtract/tickExtract`, `complete` | a **pipeline of post steps** (verify → extract → …) |
| progress reporting | `emit`, `hlsProgress`, `infos`, `eventFn` | a **reporter** that each transfer feeds |
| helper threads | detached `std::thread` per probe/playlist/verify/extract | a small **thread pool** for blocking jobs |

A shape that keeps today's strengths (single owner, no state locks, ordered disk lanes):

```cpp
// Runs on the engine thread; the engine owns it.
struct Transfer {
    virtual void start(TransferContext&) = 0;               // after the probe/playlist
    virtual void fill(TransferContext&) = 0;                // start requests while allowed
    virtual WriteResult onData(Request&, std::span<const char>) = 0;
    virtual void onRequestDone(Request&, Outcome) = 0;
    virtual Progress progress() const = 0;
    virtual ResumeRecord resumeRecord() const = 0;          // persisted through the lane
    virtual ~Transfer() = default;
};

struct TransferContext {   // what a transfer may use, nothing more
    RequestPool& requests;     // libcurl easy/multi, handle reuse, per-host budget
    Limiter& limiter;
    LaneWriter disk;           // IoQueue lane bound to this download
    Controller& controller;    // connection count
    Clock::time_point now;
};
```

Adding a new kind of job (DASH, FTP specifics, torrent) is then "write a `Transfer`", and a
new post-processing step is "add a step to the pipeline", without touching the reactor,
the scheduler or the other transfers. The tests to keep green while refactoring are
`tests/integration.py` (CLI behaviour incl. kill/resume, HLS, slow server, full disk) and
`tests/media_e2e.py` (the whole chain); `tests/bench.py` (throughput, CPU, memory per
scenario) and `tests/slowdisk.py` (slow-disk isolation, using the `LD_PRELOAD` shim in
`tests/tools/slowio.c`) show performance.
