# fdl roadmap

What's done, what we learned, and what comes next. Each list is ordered from easiest to
hardest: **S** ≈ an afternoon, **M** ≈ a few days, **L** ≈ a week or two, **XL** ≈ a
project of its own. Items point at evidence (a measurement or a place in the code) where
there is some; the rest are ideas, not known problems.

## Checklist

Item numbers refer to the sections below (F = feature, B = bug/robustness, Q = code
quality, P = performance).

**Done**

- [x] Native HLS downloads: parallel fragments, AES-128, in-order joining, safe resume, no skipped fragments
- [x] HLS audio renditions accepted; separate video + audio playlists merged with ffmpeg
- [x] Server push-back (429/503) retried patiently instead of failing the download
- [x] Playlist and key requests retried on transient errors
- [x] Audio language picker (GUI dialog, system language preselected)
- [x] Subtitles saved as separate files; segmented HLS WebVTT joined
- [x] yt-dlp fallback (DASH) aborts on a missing fragment instead of skipping it
- [x] Access tokens no longer end up in file names
- [x] Stale files with a part's name no longer break the merge
- [x] F1 Failure reasons kept across restarts
- [x] F2 Audio and subtitle choice in the browser menus
- [x] F3 Last subtitle choice remembered
- [x] F4 HLS size estimate from the first second
- [x] F5 VTT → SRT conversion
- [x] F6 Checksum verification (MD5 / SHA-1 / SHA-256 / SHA-512)
- [x] F7 Clean-up dialog for leftovers
- [x] Q1 `compile_commands.json` exported; `.clangd` and `.clang-tidy` added; clang-tidy clean
- [x] Q2 Platform code moved into `platform/` folders (no OS `#ifdef`s elsewhere)
- [x] Q3 `ARCHITECTURE.md`: how the code is organized

**Next — bugs and robustness**

- [ ] B1 (S) An interrupted checksum check is restored as "completed"
- [ ] B2 (S) Deleting a finished video from history leaves its subtitle files
- [ ] B3 (S) The yt-dlp fallback ignores the chosen audio language
- [ ] B4 (M) On Windows, stopping yt-dlp doesn't stop its ffmpeg

**Next — code quality**

- [ ] Q4 (S) Build and test on Windows (CI or a cross-compiler) — the `win32/` files are unverified
- [ ] Q5 (M) Split the HLS code out of `Engine.cpp` (1225 lines)
- [ ] Q6 (M) Include hygiene: the ~500 "missing direct include" hints

**Next — features**

- [ ] F8 (M) Per-download speed limit
- [ ] F9 (M) Season / playlist downloads
- [ ] F10 (M) Several queues with priorities
- [ ] F11 (M) After-download actions
- [ ] F12 (M) Cookies and passwords in the system keyring
- [ ] F13 (M) Translations (Italian first)
- [ ] F14 (M) Native DASH
- [ ] F15 (L) Live HLS recording
- [ ] F16 (L) Remote control (local web page / API)
- [ ] F17 (L) Windows and macOS packages
- [ ] F18 (L) Site grabber
- [ ] F19 (XL) BitTorrent / magnet
- [ ] F20 (XL) Built-in extraction for common sites without yt-dlp

**Next — performance**

- [x] P1 (S) Real preallocation instead of sparse files — "disk full" detected at once instead of after writing everything
- [x] P2 (S) Batch HLS sidecar writes — small-hls −9 %
- [x] P3 (S) Stop the 10 ms wake-ups with a speed limit on — CPU −63 % at 1 MiB/s; helper threads wake the worker
- [x] P4 (S) Reuse curl easy handles — no measurable gain locally
- [ ] P5 (M) One connection budget per host
- [ ] P6 (M) Remember each host's best connection count
- [ ] P7 (M) Control HTTP/2 multiplexing
- [ ] P8 (M) Split big HLS fragments into byte ranges
- [ ] P9 (M) Resolve before the click
- [ ] P10 (M) Decrypt and write as data arrives
- [x] P11 (L) Disk writes off the network thread — IoQueue lanes: fast download next to a slow disk 14.7 s → 0.25 s
- [ ] P12 (L) Skip the ffmpeg merge pass
- [ ] P13 (L) No read-back of parked fragments
- [ ] P14 (XL) Several engine threads
- [ ] P15 (XL) io_uring backend
- [ ] P16 (XL) Multi-mirror downloads

---

## Findings so far

**Measurements** (October 2026, this machine, a long HLS video on a CDN that limits each connection):

| Test                                       | Result                                   |
|--------------------------------------------|------------------------------------------|
| 1 connection, 1 fragment                   | 0.12 MB/s (CDN throttles per connection) |
| 1 fragment split into 8 byte ranges        | 1.07 MB/s                                |
| 8 / 16 / 20 sustained connections          | 2.4 / 3.1 / 3.4 MB/s                     |
| 24 / 28 / 32 sustained connections         | 1.6 / 0.8 / 3.4 MB/s, with 14 / 23 / 98 × HTTP 503 |
| Full fdl media job (video ‖ audio, 32 max) | 280 MB in 90 s, peaks 4.2–4.9 MB/s; 56 min episode in sync to the end |
| Protocol                                   | Streaming CDN: HTTP/1.1 · Google CDN: HTTP/2 |

**What they taught us**

- **More connections is not automatically faster.** Past a server's limit, extra
  connections cause 503s and *lower* throughput (24–28 connections did worse than 16). The
  goal is to stay just under each server's limit and make each connection count.
- **"Fragment not found" usually means "server busy".** yt-dlp's failure on fragment 51 was
  a run of 503s at 32 connections; silently skipping such fragments is what desynced audio
  and video. fdl now never skips and retries 429/503 for up to ~15 minutes.
- **A playlist's `BANDWIDTH` is a peak, not an average.** The early size estimate started
  about 25% high on Apple's sample stream and then converged; fine for a progress bar, not
  for anything stricter.
- **HLS subtitles can be one big segment.** Some sites serve each subtitle as a single
  WebVTT "fragment" covering the whole episode, with no headers of its own (it needs the
  video's Referer).
- **The editor's errors came from missing compile flags**, not from the code: without
  `compile_commands.json` clangd can't find Qt or the project headers. With it, all files
  compile clean.
- **The Windows code has never been built here.** It was split into `win32/` files
  unchanged, but there is no Windows compiler on this machine.
- **The GUI runs from `~/.local/bin`.** Changes reach it only after
  `packaging/install.sh` and a restart from the tray.

---

## Bugs and robustness

1. **(S) An interrupted checksum check is restored as "completed".** At startup
   `MainWindow` turns every stored "extracting" row into "completed"
   (`MainWindow.cpp:141`), and the checksum check is shown as an extracting phase. Quitting
   during the check leaves an unverified file marked done. Store a separate state, or
   re-run the check on restore.
2. **(S) Deleting a finished video from history leaves its subtitle files.** Only the video
   path is removed (`MainWindow.cpp:552`); the `MediaJob` that knows the subtitle files only
   exists for downloads started in this session. Store the subtitle paths with the record.
3. **(S) The yt-dlp fallback ignores the chosen audio language.** `ytdlpArgsFor()` builds
   the format filter without it. Add `[language=…]` to the audio part of `-f`.
4. **(M) On Windows, stopping yt-dlp doesn't stop its ffmpeg.** `platform/win32/ProcessGroup.cpp`
   is a no-op; use a job object so the whole process tree goes together.

## Code quality

1. ✅ `compile_commands.json` exported, `.clangd` / `.clang-tidy` added, clang-tidy clean.
2. ✅ Platform code moved into `platform/` folders.
3. ✅ `ARCHITECTURE.md`.
4. **(S) Build and test on Windows** — a CI job, or at least a MinGW cross-compile of
   `fdl_core` and `fdl-cli` — so the `win32/` files are verified.
5. **(M) Split the HLS code out of `Engine.cpp`** (now 1225 lines): an `HlsTransfer` next
   to the segmented transfer, sharing the connection and limiter plumbing.
6. **(M) Include hygiene.** clang-tidy reports ~500 "no header providing X is directly
   included" hints (mostly Qt and standard-library types arriving through other headers).
   Harmless today; fixing them makes headers safe to reorder. clangd hides them by default.

---

## Features

### S — easy (all done, October 2026)

1. ✅ **Failure reasons are kept** in the database and shown after a restart.
2. ✅ **Audio and subtitle choice in the browser menu** (popup and in-page menu share
   `extension/tracks.js`); choosing there skips fdl's own dialog.
3. ✅ **Last subtitle choice remembered** and preselected (matched by language, so "ita"
   also matches "it").
4. ✅ **HLS size estimate from the start**: yt-dlp's bitrate or the master playlist's
   `BANDWIDTH` × duration, blended into the measured value as fragments arrive.
5. ✅ **VTT → SRT conversion** (`webVttToSrt`, no ffmpeg), chosen per download.
6. ✅ **Checksum check** (MD5 / SHA-1 / SHA-256 / SHA-512) in the Add dialog and CLI.
7. ✅ **Clean up** dialog for leftovers of interrupted downloads (moves to the trash).

### M — medium

8. **Per-download speed limit** next to the global one (the engine has one global
   `Limiter`; give each task an optional bucket that draws from the global one).
9. **Season/playlist downloads.** `parseYtdlpJson` rejects playlists. Show the entries,
   let the user tick episodes, queue one media job each with the same quality, audio and
   subtitle choice.
10. **Several queues with priorities**, drag-and-drop reordering, and a schedule per queue
    (today: one queue, one global time window).
11. **After-download actions:** open the folder, run a command, sleep/shut down when the
    queue is done.
12. **Store cookies and passwords in the system keyring** (libsecret / Keychain / Windows
    Credential Manager). The README notes they're kept in plain text in `fdl.db`.
13. **Translations.** The GUI already uses `tr()`; add an Italian `.ts` file and load it
    by system locale.
14. **Native DASH (`.mpd`)**: the same parallel-fragment engine as HLS. It is the last
    format that still goes to yt-dlp.

### L — hard

15. **Record live HLS streams** (refused today): poll the playlist, fetch new fragments,
    stop on user request or `#EXT-X-ENDLIST`.
16. **Remote control:** a small local HTTP/JSON API plus a web page to add and watch
    downloads from a phone on the same network.
17. **Windows and macOS packages** (MSI / DMG) with signed binaries and auto-update.
18. **Site grabber:** download all linked files of a given type from a page, with depth
    and filters (an IDM feature).

### XL — very hard

19. **BitTorrent/magnet support** via libtorrent, in the same queue and limiter.
20. **Built-in extraction for common sites without yt-dlp.** Removes the external
    dependency and its 3–10 s lookup, but means following every site's changes.

---

## Performance

### S — easy

1. **Real preallocation.** `File::resize` uses `ftruncate`, which makes a sparse file:
   segments written at random offsets fragment it on disk, and a full disk is only
   noticed mid-download. Use `posix_fallocate` (Linux), `SetFileValidData`/`SetEndOfFile`
   (Windows), `F_PREALLOCATE` (macOS) — one function per `platform/` folder.
2. **Batch HLS sidecar writes.** `appendParked` rewrites and renames the `.fdl.json` after
   every in-order fragment. Write it at most once a second, plus on pause/fail; crash
   safety is unchanged because a resume truncates to the recorded size anyway.
3. **Stop the 10 ms wake-ups.** With a speed limit on, the worker polls every 10 ms. Sleep
   until the token bucket next has enough tokens instead.
4. **Reuse curl easy handles** (`curl_easy_reset`) instead of creating one per fragment or
   chunk. Connection reuse already happens through the multi handle's pool; this only
   saves setup work, so it's a small gain for playlists with thousands of short fragments.

### M — medium

5. **One connection budget per host.** Video and audio parts of a media job (and any other
   download from the same CDN) each run their own controller up to the 32 maximum, so
   together they overshoot a limit of ~20 and cause the 503 storms. Share a per-host
   controller across tasks and split its connections among them.
6. **Remember each host's best connection count.** Every download starts at 4 and spends
   its first ~10 s ramping up, then rediscovers the same limit (~16 for the CDN measured). Store
   the settled value per host and start there.
7. **Control HTTP/2 multiplexing.** On HTTP/2 hosts (Google's CDN is one) libcurl sends all
   of fdl's parallel requests as streams over **one** TCP connection, so splitting a file
   doesn't add bandwidth when the server or network limits per TCP connection. Measure on
   YouTube; if separate connections win, set `CURLMOPT_PIPELINING = CURLPIPE_NOTHING` (or
   `CURLOPT_PIPEWAIT = 0`) for those tasks.
8. **Split big HLS fragments into byte ranges.** The CDN supports ranges, and one fragment
   in 8 ranges went from 0.12 to 1.07 MB/s. It doesn't raise the host limit, but it removes
   the slow tail (the last few fragments on one connection each), lets in-order appending
   proceed sooner, and helps playlists with long (10 s+) segments.
9. **Resolve before the click.** `yt-dlp -J` takes several seconds. When the extension
   sniffs a playlist, start resolving in the background so the format menu and the
   download start instantly (the 20-minute cache already exists).
10. **Decrypt and write as data arrives.** HLS fragments are buffered whole in memory
    (needed for AES-CBC as written), so memory grows with connections × fragment size.
    `EVP_DecryptUpdate` works on chunks; keep only the 16-byte CBC tail per connection.

### L — hard

11. **Move disk writes off the network thread.** All transfers run on one worker thread,
    and `pwrite` happens inside curl's write callback, so a slow disk (USB stick, NAS,
    full SMR drive) stalls every download at once. Use an I/O thread with a bounded queue
    and pause transfers (`CURL_WRITEFUNC_PAUSE`) when it fills up.
12. **Skip the ffmpeg merge pass.** After downloading, ffmpeg reads both streams and
    writes the merged file again: about 1.8 GB of extra reading and writing for a 1080p
    episode. Write video and audio straight into an MKV/MP4 container while downloading
    (libavformat, in order, as appending already guarantees), or at least merge with
    `copy_file_range` / reflinks where the filesystem supports them.
13. **No read-back of parked fragments.** Out-of-order fragments are written to
    `.fdlfrags/`, then read back and written again into `.part`. Once all earlier sizes are
    known, write directly at the final offset, or move the data with `copy_file_range`.

### XL — very hard

14. **Several engine threads** (one curl multi each, downloads spread across them) for
    multi-gigabit links where one thread's TLS decryption and callbacks become the limit.
15. **io_uring I/O backend on Linux** (batched, zero-copy writes) behind the same `File`
    interface.
16. **Multi-mirror downloads:** fetch the same file or playlist from several mirrors or CDN
    edges in parallel when a site offers them, with per-mirror controllers. Gains depend
    entirely on the site.
