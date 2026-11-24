# How the fdl code is organized

This is the map for working on fdl: what each part does, how a download flows through
them, and the rules that keep the parts separate. For building and using fdl see
[README.md](README.md); for what's planned see [ROADMAP.md](ROADMAP.md); for a detailed,
from-the-ground-up explanation of the download engine (networking background, threads,
memory, locks, hot paths) see [ENGINE.md](ENGINE.md).

## The big picture

```
 Browser                      fdl                                                  Disk
┌──────────────┐ native ┌──────────┐ local  ┌─────────────────────────────────┐
│ extension/   │ msgs   │ host/    │ socket │ daemon/ fdl-daemon (Qt Core)    │
│ background.js├───────►│ fdl-host ├───────►│  service/ Service + Server:     │
│ popup.js     │◄───────┤          │◄───────┤   smart decisions, habits,      │
│  (downloads  │        └──────────┘        │   MediaJob / YtdlpJob           │
│   panel)     │                            │        │ uses                   │
└──────────────┘     ┌──────────────────┐   │        ▼                        │
                     │ gui/ fdl-gui     │◄─►│ core/ fdl_core (no Qt)          │──► files,
                     │ (a window, on    │   │  Engine, Store (SQLite),        │    .part,
                     │  demand)         │   │  Settings                       │    .fdl.json
                     └──────────────────┘   └─────────────────────────────────┘
   cli/ fdl-cli ── uses core/ directly
        external tools: yt-dlp (page → stream URLs), ffmpeg (merge / convert)
```

- The **daemon** does everything except drawing: it owns the engine, the database, the
  media jobs and the smart-download decisions. It is started on demand (by the browser
  host or the window), keeps downloads going with no window open, and tells you what
  happens through desktop notifications.
- The **window** (`fdl-gui`) is a view of the daemon. It connects over the socket, mirrors
  the list and the settings, and sends commands. Closing it leaves every download running.
  When the daemon needs a person (a download it has no habit for, the quality of a video)
  it sends a *question*; with no window open it starts one just to ask, which quits when done.
- The **extension's popup** is a second, lighter view: live list, pause/resume/remove, open
  the file or folder, and "Open fdl".

- **`core/`** (`fdl_core`, a static library) does the downloading. It has no Qt and no GUI
  code: the CLI and the tests use it directly.
- **`service/`** (`fdl_service`, Qt Core + Network, no widgets) is the application logic:
  `Service` (rows, settings, habits, decisions, questions), `Server` (the socket protocol, see
  `Server.hpp`), `Protocol` (JSON for rows and media), and the *jobs* that drive yt-dlp and
  ffmpeg around the engine for video pages.
- **`daemon/`** (`fdl-daemon`) is `Service` + `Server` in a `QCoreApplication`.
- **`gui/`** (`fdl-gui`) is the Qt Widgets window: list, dialogs, tray. `Client` is its
  connection to the daemon.
- **`host/`** (`fdl-host`) is the small bridge the browser starts for native messaging; it
  forwards messages to the running `fdl-gui` over a local socket (and starts it if needed).
- **`extension/`** is the WebExtension: it intercepts downloads, finds video on pages, and
  shows the format / audio / subtitle menus.
- **`cli/`** (`fdl-cli`) is a command-line front end to the engine; the integration tests
  drive it.

Dependencies only point downwards: gui → core, cli → core. core never includes anything
from gui, cli or host.

## Directory by directory

### `core/` — the download engine

Public headers are in `core/include/fdl/` (what other targets may use), private ones and
all sources in `core/src/`.

| File | Responsibility |
|------|----------------|
| `Engine.hpp/.cpp` | Runs every download on **one worker thread** with one libcurl multi handle. Public methods are thread-safe: they post commands to the worker. Holds the `Task` (one download) and `Conn` (one HTTP request) structures, segmented downloads, HLS downloads, the global speed limiter, sidecar resume files, checksum checking and extraction hand-off. |
| `Download.hpp/.cpp` | The data types shared by everyone: `DownloadRequest` (what to download, persisted as JSON), `DownloadInfo` (live progress snapshot sent with every event), `State`, `Segment`, `ProbeResult`. |
| `Probe.cpp`, `CurlCommon.hpp` | The initial HEAD / ranged GET that finds size, resumability and file name; `applyCommonOptions()` sets the libcurl options every request shares (timeouts, proxy, cookies, headers). |
| `Segment.hpp/.cpp` | Splitting a file into byte ranges and re-splitting the largest one when a connection is free. |
| `ConnectionController.hpp` | The adaptive connection count (TCP-CUBIC-like). Header-only, unit-tested on its own. |
| `SpeedMeter.hpp` | Windowed speed averaging. |
| `Hls.hpp/.cpp` | HLS: playlist parsing (master and media), URL resolution, AES-128 decryption, and `fetchHls()` which loads a playlist and its keys (with retries). The engine does the actual fragment transfers. |
| `Media.hpp/.cpp` | Everything about *video pages* that isn't Qt: parsing yt-dlp's `-J` JSON, the quality menu (`mediaOptions`), picking streams (`selectMedia`, with the audio language), audio tracks, subtitles, and subtitle text helpers (`joinWebVtt`, `webVttToSrt`). |
| `Extract.hpp/.cpp` | Archive extraction with libarchive (parallel for zip). |
| `Checksum.hpp/.cpp` | Parsing "sha256:…" style checksums and hashing files (OpenSSL). |
| `Leftovers.hpp/.cpp` | Finding debris of interrupted downloads for the clean-up dialog. |
| `Store.hpp/.cpp` | SQLite persistence: the download list (`downloads` table, with automatic column migrations) and key/value settings. |
| `Settings.hpp/.cpp` | User settings and their JSON form; categories and which folder a file goes to. |
| `Queue.hpp/.cpp` | The scheduler's time window. |
| `Url.hpp/.cpp` | URL parsing and file-name helpers (sanitizing, unique names). |
| `platform/` | Operating-system specific code; see [Platform code](#platform-code). |

### `gui/` — the Qt application

| File | Responsibility |
|------|----------------|
| `main.cpp` | Startup: single instance (forwards arguments to a running one), local socket server for `fdl-host`, quit on SIGTERM. |
| `MainWindow` | The window, toolbar, tray; owns the `Engine`, the `Store` and the jobs. Routes engine events to the list (and hidden *part* events to their `MediaJob`), handles messages from the browser, persists every state change. |
| `DownloadModel` | The table model behind the download list (one `Row` = stored record + live info). |
| `ExternalJob.hpp` | Interface for downloads not run by the engine directly: start / stop / remove, progress via an `updated(DownloadInfo)` signal. |
| `MediaJob` | A video page: asks `MediaResolver` for the streams, has the engine download the chosen video, audio and subtitle streams as hidden *part* downloads (plain files or HLS), then runs ffmpeg to merge or convert. Refreshes expired stream URLs and resumes. |
| `MediaResolver` | Runs `yt-dlp -J` and caches the result for 20 minutes, so the browser's format menu and the download that follows share one lookup. |
| `YtdlpJob` | Fallback for what fdl can't fetch itself (e.g. DASH): yt-dlp downloads the whole thing, fdl shows its progress. |
| `AddDownloadDialog`, `MediaTracksDialog`, `ProgressDialog`, `SettingsDialog`, `CleanupDialog` | Dialogs. `MediaTracksDialog` asks for the audio language and subtitles when a video offers a choice. |
| `Languages.hpp` | Language-code helpers for display and defaults (system language, remembered choices). |
| `ClipboardWatcher`, `Cookies`, `Format.hpp`, `Ipc.hpp` | Clipboard monitoring; browser cookies → temporary cookies.txt for yt-dlp; human-readable sizes and times; the local socket name. |
| `platform/` | OS-specific code: process groups for yt-dlp/ffmpeg, quit-on-signal. |

### `host/`, `extension/`, `cli/`, `packaging/`, `tests/`

- `host/fdl-host.cpp`: reads length-prefixed JSON from the browser, forwards it to
  `fdl-gui`, writes the answer back. `host/platform/` makes stdio binary on Windows.
- `extension/`: `background.js` (download interception, media sniffing, native messaging),
  `content.js` (the "Download with fdl" button and menu on videos), `popup.*` (toolbar
  popup), `tracks.js` (the audio/subtitle pickers shared by both menus).
- `cli/fdl-cli.cpp`: argument parsing and a progress line around `Engine`.
- `packaging/`: per-user install scripts and native-messaging manifest templates.
- `tests/`: see [Tests](#tests).

## How a download flows

**A plain file** (link click, clipboard, Add dialog, CLI):

1. `Engine::add()` posts the request to the worker thread; the task waits in the queue
   until a slot is free (`maxConcurrent`, scheduler window).
2. *Probe* on a helper thread (size, ranges, name) → *prepare*: pick the path, size
   `<name>.part`, or load `<name>.fdl.json` to resume.
3. *Transfer*: `fill()` starts connections on idle segments and splits the largest segment
   when the connection controller allows another connection. libcurl write callbacks
   write at the segment's offset. The sidecar is rewritten every second.
4. *Finish*: rename `.part` → final name, delete the sidecar, then optionally verify the
   checksum and extract archives (both on helper threads, shown as a phase).
5. Every change produces a `DownloadInfo` event; the GUI updates the list and the store.

**An HLS playlist** (`DownloadRequest::protocol == "hls"`): step 2 loads the playlist and
keys (`fetchHls`) instead of probing; in step 3 each fragment is one request. Fragments are
decrypted when done and appended to `.part` strictly in playlist order; ones that finish
early wait in `<name>.fdlfrags/`. The sidecar records how many fragments/bytes are
appended, so a resume truncates any half-written fragment. A fragment that keeps failing
fails the download — it is never skipped.

**A video page** (from the extension's menu):

1. The extension asks for formats → `MainWindow::formatsReply` → `MediaResolver`
   (yt-dlp). The reply lists qualities, audio tracks and subtitles.
2. The chosen quality (+ audio / subtitles, from the menu or `MediaTracksDialog`) becomes a
   `MediaJob`. `selectMedia` picks concrete streams; each becomes a hidden engine download
   with an id from `MediaJob::partId()`.
3. When all parts are done, ffmpeg merges video + audio (stream copy) or converts audio;
   subtitles are saved next to the video (joined / converted to SRT in C++, no ffmpeg).
4. HTTP 403 on a part → the job re-resolves fresh URLs and the parts resume by
   `resumeKey`.

## Threads

(The full inventory — every thread, allocation and lock — is in [ENGINE.md](ENGINE.md).)

- **Engine worker**: all transfers, all `Task` state. Nothing else touches a `Task`.
- **I/O threads** (4, `IoQueue`): all disk writes for transfers, sidecars, renames — in
  order per download ("lane"), so a slow disk only slows the downloads that write to it.
- **Short-lived helpers**: probing, HLS playlist loading, checksum hashing and extraction
  run on detached threads that only fill a shared job object; the worker polls it.
- **GUI thread**: everything Qt. Engine events arrive on the worker thread and are queued
  over with `QMetaObject::invokeMethod`.

## Platform code

All operating-system specific code lives in `platform/` folders, and **nowhere else has
`#ifdef _WIN32`, `__APPLE__`, `Q_OS_…`** (a Qt *version* check is fine).

```
core/src/platform/
  File.hpp  Paths.hpp  Time.hpp       ← interfaces (what the rest of the code includes)
  posix/    File.cpp  Time.cpp        ← Linux + macOS
  linux/    Paths.cpp                 ← XDG folders
  macos/    Paths.cpp                 ← ~/Library/Application Support
  win32/    File.cpp  Time.cpp  Paths.cpp
gui/platform/
  ProcessGroup.hpp  QuitOnSignal.hpp
  posix/    ProcessGroup.cpp  QuitOnSignal.cpp  ProcessGroupExtras.hpp
  linux/    ProcessGroupExtras.cpp    ← parent-death signal, /proc checks
  macos/    ProcessGroupExtras.cpp
  win32/    ProcessGroup.cpp  QuitOnSignal.cpp
host/platform/
  Stdio.hpp   posix/Stdio.cpp   win32/Stdio.cpp
```

Each target's `CMakeLists.txt` compiles only the files for the platform being built
(`if(WIN32) … elseif(APPLE) … else()`). To support something new on one OS: add the
function to the interface header, then implement it in every family folder (a no-op with a
comment is fine where it doesn't apply). Interface headers include no OS headers; where a
handle must be stored, it's kept as an integer (see `File`).

Note: the Windows files are kept compiling-by-inspection only; there is no Windows build
in CI yet.

## Data on disk

| What | Where |
|------|-------|
| Settings and download list | `fdl.db` (SQLite) in `configDir()`: `~/.config/fdl`, `%APPDATA%\fdl`, `~/Library/Application Support/fdl` |
| Download in progress | `<name>.part` + `<name>.fdl.json` (resume data) next to the target; HLS also `<name>.fdlfrags/` |
| Media job parts | `<title>.f<format>.<ext>` until merged; `<title>.fdltmp.<ext>` while ffmpeg writes |
| yt-dlp process groups | `ytdlp-groups` in the Qt cache folder (to clean up after a crash) |

## Tests

| Test | What it covers | Run |
|------|----------------|-----|
| `tests/test_core.cpp` (Catch2) | Pure core logic: URLs, segments, controller, store (incl. migrations), settings, HLS parsing / AES, media selection, subtitles, checksums, leftovers | `build/tests/fdl_tests` |
| `tests/integration.py` | `fdl-cli` against `tests/server.py` (a local server with ranges, throttling, 503s, expiring links): segmented and HLS downloads, kill-and-resume, checksums | `ctest -R integration` |
| `tests/daemon_e2e.py` | A fake window against the daemon: questions, answers, single window, details on watch, the browser panel's messages, settings, habits | `ctest -R daemon_e2e` |
| `tests/media_e2e.py` | The whole chain, no display: extension message → `fdl-host` → `fdl-daemon` → fake yt-dlp → engine → ffmpeg; HLS with AES, audio choice, subtitles, failure reasons | `ctest -R media_e2e` |

`ctest --test-dir build --output-on-failure` runs all three.

## Tooling

- `compile_commands.json` is exported by CMake (`CMAKE_EXPORT_COMPILE_COMMANDS`); the
  symlink in the project root points clangd at `build/compile_commands.json`. Re-run
  `cmake -B build` after adding files.
- `.clangd` and `.clang-tidy` keep editor diagnostics meaningful: bug-prone and
  performance checks on, noisy ones off (`tests/.clang-tidy` relaxes Catch2 patterns).
  `clang-tidy -p . <files>` should print nothing.
- Code style: C++20, 4-space indent, ~120 columns, comments explain *why*. Match the
  surrounding code.
