# fdl roadmap

What's done, what we learned, and what comes next. Each list is ordered from easiest to
hardest: **S** ≈ an afternoon, **M** ≈ a few days, **L** ≈ a week or two, **XL** ≈ a
project of its own. Items point at evidence (a measurement or a place in the code) where
there is some; the rest are ideas, not known problems.

## Plan — next steps (22 November 2026)

Where we are: the engine downloads files, segmented and HLS, with an adaptive connection
count; the browser extension sends a video with one click; the app decides (smart downloads
learn your folders/qualities per site); videos are named from the page; the UI is themed
(light/dark) with a Steam-style speed graph. This plan orders what is left by *value to the
person clicking "download"*, not by difficulty (sizes S/M/L/XL as below). Each phase ends
with something measurable.

### Phase 1 — Trust: it must keep working (1–2 weeks)

The yt-dlp breakage after the Python upgrade showed the weakest spot: fdl depends on tools
outside itself and fails with a vague message when they rot.

- [ ] **T1 (S) Health check on start** — verify `yt-dlp` runs (not just exists), `ffmpeg`
  exists, the download folder is writable and has space; show a banner with a one-click fix
  ("yt-dlp is broken: reinstall") instead of a failed download later.
- [ ] **T2 (M) yt-dlp self-management** — find the newest of several installs, update it
  (`yt-dlp -U` or a pinned standalone binary in `~/.local/share/fdl/`) when a lookup fails with
  an extractor error (the usual cause is a site change), and retry once.
- [ ] **T3 (M) GUI smoke tests** (offscreen): add dialog, smart auto-start, media dialog,
  progress dialog with 50 000 segments (the freeze regression), theme switch. Today only the
  engine and the IPC path are tested.
- [ ] **T4 (S) Fix B1–B3** from the bug list; **T5 (M)** CI that builds + runs all tests +
  the benchmarks, failing on a >15 % regression (`tests/bench/bench.py`, `gui_bench.py`).

Done when: breaking yt-dlp on purpose gives a banner and a working fix in one click, and CI is
green on every change.

### Phase 2 — Smart downloads that feel like magic (2–3 weeks)

- [ ] **S1 (M) Show/season folders** — with the show/season/episode already read from the page
  (`extension/meta.js`), save to `Video/Series/<Show>/Season 02/`, and use the drop-down's
  nested folders as the source of truth (match existing folder names, ignore case/punctuation,
  create when new). Movies go to `Video/Films/`.
- [ ] **S2 (M) Naming templates** — `{show} - S{season}E{episode} - {title}` editable in
  Options, with a live preview; keep the plain-title fallback.
- [ ] **S3 (M) "What fdl learned" editor** — list per site: folder, quality, audio, subtitles;
  edit or delete a row (today only "forget everything").
- [ ] **S4 (M) Season / playlist downloads (F9)** — detect an episode list on the page and
  offer "download the rest of the season" as one click; queue one job per episode with the
  same choices.
- [ ] **S5 (S) Duplicates** — recognise a video/file already downloaded (same site + id or
  same name + size) and say so, instead of creating "name (1)".
- [ ] **S6 (S) Notifications that act** — "Completed" with *Open* / *Show in folder* buttons;
  a failed download offers *Retry now* and shows the reason in plain words.

Done when: sending three episodes of a show from the browser, with no dialog, produces three
correctly named files in the right season folder.

### Phase 3 — Speed and footprint (ongoing, measure first)

Already shipped: per-connection HTTP/2 streams turned off (P7 — "8 connections" were one TCP
connection), HLS starts at full width and no longer sawtooths, default max connections 16
(adaptive start 8), a 25 ms housekeeping tick, a 50 Hz limiter, in-place AES, glibc arenas
capped. Measured on loopback (so only the CPU/memory side, not the network): −10…15 % CPU,
AES peak memory 137 → 105 MiB; the real gain is on links with per-connection throttling.

- [ ] **P5 (M) One connection budget per host** — 3 downloads × 16 connections to one CDN is
  48; share a per-host cap and divide it.
- [ ] **P6 (M) Remember each host's best connection count** (the adaptive controller's result)
  and start there next time.
- [ ] **P8 (M) Split big HLS fragments into byte ranges** — fixes the slow tail
  (`tail-hls`: 16 s for 12 fragments with 8 connections).
- [ ] **P10 (M) Decrypt on the disk threads**, not the network thread (the padding length is
  readable from the last two blocks, so offsets stay known) — frees the network thread at
  >500 MB/s.
- [ ] **P9 (M) Resolve before the click** — the extension already prefetches formats; also
  prefetch the playlist and first fragments for the one-click path.
- [ ] **P11 (M) Keep out-of-order HLS fragments in memory** (bounded) instead of temp files.
- [ ] **P12 (S) Measure the GUI under 500 downloads in the list** (model updates, sidebar
  counts, persistence) and virtualise whatever is O(n) per event.
- [ ] **P13 (L) Real-network benchmark** (a rented VM or `tc netem` for latency/loss) — the
  loopback numbers say nothing about congestion behaviour; tune CUBIC constants there.

Done when: a documented table of throughput on three real links (home, VPS, per-connection
throttled CDN) beats the browser's own downloader and yt-dlp `-N 16`.

### Phase 4 — Control (3–4 weeks)

- [ ] **F8 (M) Per-download speed limit** and a one-click "turbo / limit" toggle in the header.
- [ ] **F10 (M) Queues with priorities**, drag to reorder; the scheduler per queue.
- [ ] **F11 (M) After-download actions** — open, run a command, shut down/sleep, move into
  the media library.
- [ ] **F12 (M) Secrets in the system keyring** (cookies, passwords) instead of the database.
- [ ] **F13 (M) Translations** (Italian first).

### Phase 5 — Reach (a month)

- [ ] **F17 (L) Packaging** — Flatpak (the user's browsers are Flatpak: the host wrapper
  already exists), RPM, AppImage; Windows/macOS builds (Q4 first: the `win32/` code is
  unverified).
- [ ] **Firefox** — verify the Manifest V3 extension (background `scripts`, `tabs.sendMessage`
  `frameId`) and publish it.
- [ ] **F16 (L) Remote control** — a local web page/API: add and watch downloads from a phone.

### Phase 6 — Big bets (decide later, each is a project)

- [ ] **F14 (M→L) Native DASH** (so the yt-dlp fallback is rarely needed).
- [ ] **F15 (L) Live HLS recording**.
- [ ] **F18 (L) Site grabber** (mirror a folder/page of links).
- [x] **F19 (XL) BitTorrent / magnet** — basic support done (see T1 below).

### Not planned

DRM circumvention (Encrypted Media Extensions are detected and refused), and anything that
needs a hosted service.

### How we decide

1. A regression in speed, memory or the freeze gets fixed before any feature.
2. A feature ships only with a test (engine: unit/integration; app: offscreen smoke test).
3. After each phase: update this file, the README and the benchmark table.

## Plan — extension-first, headless engine, torrents (24 November 2026)

Direction set by the owner: most people rarely open a download manager, so the browser
extension is the main surface. The engine runs headless; the window is something you open to
see more. Magnet links and `.torrent` files come too. Ideas borrowed from the Prism review
(`prism/`, MIT) are marked ★.

**E0 (done) Compact engine tables.** `SegmentTable`: 16 bytes a segment, sorted and tiling
(start = previous end + 1), finished neighbours merged, so the table holds ~2 entries per
connection however often a file is split. `SpeedMeter` is a fixed ring (no `std::deque`).
The disk queue merges interleaved writes (look-back of 32 jobs, never past a barrier), starts
buffers at 128 KiB instead of 1 MiB and recycles four. The network loop no longer builds a
`deque` per iteration. Measured on a 96 MB, 16-connection run: allocation calls 10 808 → 7 858
(−27 %), peak heap 3.80 → 1.47 MB (−61 %). About 3 300 of the rest are OpenSSL/curl start-up.

**E1 (M) Remaining allocation sites.** `HlsTransfer` keeps per-fragment vectors and a body
string per fragment; `Engine::emit` builds a `DownloadInfo` with four strings per event — send
a compact diff (id, state, bytes, speed) and the full info only on change, and only build
segment/connection lists while a details window is open.

**H1 (done) The daemon: `fdl-daemon`.** `fdl_core` already has no Qt. The daemon owns the engine,
the SQLite store, habits and settings, and listens on a local socket (JSON lines, versioned).
The native-messaging host talks to it directly, so a click never needs the window.
Media (yt-dlp/ffmpeg) jobs are Qt code in `gui/src/media` today; they move to core first (H0).
**H0 (done)** Move `MediaJob`, `YtdlpJob`, `MediaResolver` and cookie handling out of Qt
(`QProcess` → `platform/Process`), keeping their tests green.
**H2 (done)** The window becomes a client: the model fills from daemon events; it can be
closed and reopened with no download interrupted. Start the daemon on demand from the host
(and as a systemd user service / login item), one instance per user.
**H3 (done, partly)** Notifications when no window is open (`notify-send` / `osascript`; Windows is a stub). Still open: buttons on them — "Downloading…", "Done — Open / Show
in folder" (the GUI's S6).
**H4 (done, unverified in a real browser) Replace the browser's download panel.** The extension shows the live list in its popup
(speed, progress, pause/cancel) and hides the browser's own download shelf/bubble where the
browser allows it (to verify per browser: `downloads.setUiOptions` / `setShelfEnabled`).
"Open fdl" jumps to the details window. ★ Fail open: if the daemon can't be reached the browser
downloads normally.

**T0 (done, 25 November 2026) Choose the torrent library.** libtorrent-rasterbar 2.0 (installed from `rb_libtorrent-devel`). Original note: Recommended: libtorrent-rasterbar (BSD, what qBittorrent
uses; Fedora `rb_libtorrent-devel`). It is not installed here and there is no sudo, so either
install it, or fetch it with CMake (needs Boost headers, which exist). Writing our own client is
out of the question. It runs inside the daemon, behind a `TorrentTransfer` with the same
`Transfer` concept as HTTP/HLS, so queues, limits, the list and the extension treat it alike.
**T1 (done in part, 25 November 2026: add by magnet / .torrent link / file, extension capture, pause + resume data, remove with files; still open: file picker, seeding rules, port/encryption settings, per-torrent limits)** Magnet/`.torrent` add (extension link capture for `magnet:` and `.torrent`, drag and
drop, paste), file picker, progress/peers/ratio, seeding rules (stop at ratio/time, off by
default), DHT/PEX/LSD, port and encryption settings, resume through libtorrent's own fast-resume.
**T2 (M)** Per-torrent and global limits through the existing `Limiter`; share the host connection
budget so a torrent doesn't starve browser downloads.

**Order:** H0 → H1 → H2 → H3 → H4, with T0/T1 once H1 exists (the torrent engine belongs in the
daemon, so building it before would mean building it twice). E1 anywhere.

**U1 (done) The window rework, borrowing Prism's ideas** (24 November 2026). Token-based
palette (`gui/ui/Theme.hpp`: surfaces, text, status colours, a spectrum of 8 for
connections), seven accent colours (Settings → Appearance), sidebar with section labels,
right-aligned counts and a total-speed card with a one-minute sparkline, a title row with
state chips (All / Active / Waiting / Completed / Failed), a detail pane under the list for
the selected download (Connections with the file map, Speed, Info; the daemon sends its
segments only while it is selected), per-connection colours that stay with a connection
until it ends, Ctrl+K search, and a status bar with free disk space and the engine's state.
One drawn line-icon set (`gui/ui/Icons.hpp`, no emoji, follows theme and accent), a logo, category
icons and a selected-item bar in the sidebar, Options and a theme toggle in its footer. The window
opens sized to the screen (it used to be 1180x740 with a 1147 px minimum width), remembers its
geometry, and the progress dialog never grows taller than the screen. Addresses, paths and
errors are shown in `ElidedLabel`s (a plain word-wrapped label asks for the width of its longest
word: a 700-character signed URL made the window 5359 px wide). The connection list uses up to
three columns, the panel sizes itself to the connections and has an expand button.
`tests/tools/screenshots.py` renders the window in both themes against an isolated daemon
for review. Still open from the Prism list: mini window, drop zone, "Later" split button,
duplicate handling, Trash, batch URL patterns, browser-integration status/repair page.

**U2 (done) Calmer numbers, honest bottleneck data, fewer interruptions** (25 November 2026).
`RateEstimator` (EMA rate, a time-left that counts down and is corrected only when the estimate
really moves) feeds every speed and ETA on screen; windows get one progress update a second.
Per-download counters (`TransferStats`: bytes on the wire, requests, failed, connections opened,
average wait for the first byte) show in the Info tab and in `fdl-cli`'s summary. Stalled
connections (30 s, was 60) now count as push-back. A media download keeps the page it was found on
and gets fresh links from it by itself when the saved ones expire (3 refreshes without progress;
progress resets the count). The Add dialog never changes size while the server answers; folders
are chosen with the desktop's own dialog (portal), non-blocking. The extension popup shows title,
thumbnail, progress and status, paints from a cache first, and opens a finished download with one
click (file, or its folder) even when no window is open.
**Measured (this machine, Wi-Fi 6, ~70 MiB/s ceiling):** fdl = curl on plain files; the app's speed
= the network card within 1-5 % on HLS; per-fragment request latency is what costs HLS throughput
(1 MiB fragments at 8 MiB/s per connection and 300 ms wait: 29 % of ideal).

**U3 (done) HLS latency, calmer bars, a quieter extension** (25 November 2026).
HLS windows may now probe up to twice the connection setting (max 32) in steps of two, judged
every second: a step stays only if throughput rose by 4 %, a flat link spaces the probes further
apart, push-back ends probing. On a local server with 400 ms first-byte delay and 2 MiB/s per
connection (120 x 1 MiB fragments): 8 connections 14.0 s -> 8.8 s, 16 connections 7.6 s -> 6.1 s.
The daemon sends progress 5 times a second but speed and time left once a second, so bars glide
and numbers stay readable. The extension popup lost its big button (fdl takes downloads over);
the header has three switches (take over browser downloads, smart mode, the video button on this
site), the list is one slim bar per download: a finished one opens, one in progress opens fdl's
window on it (`show` carries the download id), and bars glide between reports from speed. The
in-page video button is a small round icon that opens into "Download with fdl" on hover; its x hides
it on that site.

**U4 (done) Stabilising: HLS budget, 0 % bar, YouTube, playlists, extension, dialogs** (25 November 2026).
*64 connections:* U3's probing (up to 2x the setting) ran in each of a video's two streams, and each
stream also got the full setting: 16 x 2 x 2. A download now has one budget (the setting) shared by
its streams by size; probing stays, per stream. *0 % bar:* a job's size was unknown until every
part had a size, and an HLS part only had one after its first fragment finished (or a bitrate hint
existed). Parts now fall back to bitrate x duration, and an HLS stream with no hint takes its total
from the lengths the first answers announce (16 MiB of 16 MiB-in-total shown from the first byte).
*YouTube:* the browser's User-Agent/referrer are no longer handed to yt-dlp for YouTube (its API
clients need their own; a borrowed one gets HTTP 400 / "Precondition check failed"); errors of that
family make fdl run `yt-dlp -U` once (at most every 6 h) and retry, then once more without cookies;
a missing JavaScript runtime (deno) is named in the error. *Playlists:* a YouTube playlist address
(extension popup button, or `add` with handler media) lists its videos (`--flat-playlist`), a dialog
picks videos and one quality, each becomes its own download in a folder named after the list.
*Extension:* pause and cancel (deletes the partial file) on running downloads, a finished one
opens the file manager with the file selected (D-Bus FileManager1; `open -R` on macOS), a toolbar
icon that fills clockwise with the fastest download's progress (drawn on a canvas; the logo when
idle), a playlist button on YouTube pages. *Dialogs:* shared header/button kit, visible check
boxes, spin and combo arrows, a Playlist dialog; Options, Clean up and Download video use it.
Not reproduced: the "request format" error itself (anonymous downloads of 3 videos worked here);
the hardening above addresses its known causes.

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
- [x] One-click browser downloads: the extension never asks; the app decides (smart downloads, folder/quality memory)
- [x] Videos named from the page (show, season, episode), not yt-dlp's id
- [x] Themed UI (light/dark following GNOME), card list, Steam-style speed graph, progress dialog that can't freeze
- [x] Folder drop-down: default folder, nested sub-folders, recent folders, new folder
- [x] yt-dlp lookups retry as Chrome (curl_cffi) / plain on 403/410; clearer "cannot start" errors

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
- [x] P7 (M) Control HTTP/2 multiplexing — one TCP connection per request (`CURLPIPE_NOTHING`); "8 connections" used to be 8 streams on one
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
