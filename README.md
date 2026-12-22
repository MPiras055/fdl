# fdl — fast downloader

An original, cross-platform download manager in C++20 with IDM-style features:
segmented downloads with dynamic re-splitting, pause/resume (also after crashes), a
global speed limit, a queue with a time-window scheduler, categories, a Qt6 GUI with
tray and clipboard monitoring, and browser integration through a WebExtension plus a
native-messaging host.

See [ARCHITECTURE.md](ARCHITECTURE.md) for how the code is organized, [ENGINE.md](ENGINE.md)
for how the download engine works in detail, and
[ROADMAP.md](ROADMAP.md) for planned features and performance work.

## Install

Download the file for your system from the [latest release](../../releases/latest): the Windows
setup (`…-windows-x64-setup.exe`) or the Linux tarball (`…-linux-x86_64.tar.gz`, then run its
`install.sh`). Both install the programs and the dependencies (yt-dlp, ffmpeg, Qt libraries on
Linux) and connect the browsers. Installed copies update themselves from the releases (Options →
*Check for updates*). How releases are made and trusted: [docs/RELEASING.md](docs/RELEASING.md).

## Build

Fedora:

    sudo dnf install cmake ninja-build gcc-c++ libcurl-devel openssl-devel libarchive-devel qt6-qtbase-devel sqlite-devel json-devel catch-devel rb_libtorrent-devel
    cmake -B build -G Ninja
    cmake --build build
    ctest --test-dir build --output-on-failure

Windows/macOS: use the vcpkg manifest (`vcpkg.json`):

    cmake -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake

`-DFDL_BUILD_GUI=OFF` builds only the core library, CLI and tests (no Qt needed).
nlohmann/json and Catch2 are fetched automatically if not installed.

## Components

| Path         | What                                                                 |
|--------------|----------------------------------------------------------------------|
| `core/`      | `fdl_core` (no Qt): probe, segmentation, engine, settings, SQLite store |
| `cli/`       | `fdl-cli URL [-n 16] [-o FILE] [-l 2m]` — Ctrl-C pauses, re-run resumes; `.m3u8` URLs download as HLS |
| `service/`   | `fdl_service` — the app without windows: decisions, habits, media jobs, the socket |
| `daemon/`    | `fdl-daemon` — the engine as a background process; browser clicks need no window |
| `gui/`       | `fdl-gui` — Qt6 window (a view of the daemon): list, details, dialogs |
| `host/`      | `fdl-host` — native-messaging bridge from the browser to `fdl-gui`   |
| `extension/` | MV3 WebExtension for Chrome/Chromium/Edge/Brave and Firefox ≥ 121    |
| `packaging/` | `install.sh` (Linux/macOS), `install.ps1` (Windows), host manifests  |

## How downloads work

1. **Probe**: `HEAD`, then `GET Range: bytes=0-0` if HEAD fails or doesn't advertise
   ranges. Gets size, resumability, filename (Content-Disposition → URL), ETag/Last-Modified.
2. **Segments**: the file is preallocated as `<name>.part` and split into N ranges.
   When a connection finishes, the largest remaining range is halved and a new
   connection takes the second half (down to 256 KiB).
3. **Transfer**: all connections of all downloads run on one libcurl multi handle in a
   worker thread; write callbacks `pwrite()` at the right offset.
4. **Resume**: `<name>.fdl.json` (URL, size, ETag, segment table) is rewritten every
   second. On restart it's validated against a fresh probe; mismatches restart cleanly.
5. Servers without range support get one connection (and restart from zero on retry).
6. **Adaptive connections**: a download starts with 4 connections and grows like TCP
   CUBIC: it doubles while throughput improves (slow start), backs off ×0.7 when the server
   pushes back (HTTP 429/503, refused/reset connections) or ×0.85 when extra connections
   stop helping, then regrows along a cubic curve. "Max connections" is the ceiling;
   turn this off in Options to use the maximum straight away.
7. **Extraction**: finished `.zip/.7z/.rar/.tar.*` files are unpacked next to the archive
   (libarchive). Zip entries are compressed independently, so they're inflated by several
   threads at once; other formats are one compressed stream and use one thread. Entries
   with absolute paths or `..` are skipped.
8. **Speed limit**: a global token bucket; connections over budget are paused via
   `CURL_WRITEFUNC_PAUSE` and resumed as tokens refill.

9. **Checksum**: give an expected MD5/SHA-1/SHA-256/SHA-512 (Add dialog → Advanced, or
   `fdl-cli --checksum sha256:…`) and the finished file is verified; a mismatch fails the
   download and keeps the file for inspection.

**Clean up** (toolbar) lists leftovers of interrupted downloads — `.part`, resume data, HLS
fragment folders, yt-dlp fragments — that no download in the list still needs, and moves
the ones you keep checked to the trash. Failed downloads keep their error message across
restarts.

GUI state lives in `~/.config/fdl/fdl.db` (`%APPDATA%\fdl`, `~/Library/Application Support/fdl`).
Note: request cookies and auth passwords are stored there in plain text so downloads can resume.

## Browser integration

    packaging/install.sh            # installs binaries to ~/.local/bin + host manifests

Then load `extension/` unpacked (`chrome://extensions` → Developer mode → Load unpacked,
or Firefox `about:debugging` → Load Temporary Add-on). The manifest carries a public key,
so the Chrome extension ID is fixed (`ccbbcnfcgnpjgaapgheahknigdolflnc`) and matches the
installed host manifest. If you repackage it with a different ID, pass `--chrome-id ID`.

The extension:
- cancels browser downloads and hands them (with cookies, referrer, user agent) to fdl,
  falling back to the browser if fdl isn't reachable — toggle in the toolbar popup;
- adds "Download with fdl" to the link/video/audio/image context menu;
- sniffs video/audio responses, shows a count badge and lists them in the popup;
- shows a "Download with fdl" button when hovering over `<video>` elements.

Streaming players (YouTube and most video sites) play from a `blob:` URL that the page
assembles from chunks, so there is no file to download directly. For those, fdl asks
[yt-dlp](https://github.com/yt-dlp/yt-dlp) (`yt-dlp -J`) for the page's streams and shows
the qualities/formats on offer (e.g. 1080p60 MP4, 720p WebM, MP3, M4A). For the one you pick,
fdl downloads the video and audio streams itself — segmented, adaptive, resumable, in
≤10 MiB requests because YouTube throttles bigger ones — then ffmpeg merges them (stream
copy, no re-encoding) or converts the audio. Expired stream links (HTTP 403) are
re-resolved and the download continues where it was. Needs `yt-dlp` and `ffmpeg`.

HLS streams (`.m3u8`) are downloaded by fdl too: the fragments of a VOD playlist are
fetched in parallel (adaptive connection count, retries with back-off), decrypted when
they use AES-128, and joined strictly in playlist order. A fragment that can't be fetched
fails the download — it is never skipped, since a gap desyncs audio and video. Resume
data records exactly how many fragments/bytes are in the `.part` file, so killing fdl
mid-download never duplicates a fragment. Separate video and audio playlists are merged
with ffmpeg; a single stream is repacked from MPEG-TS into MP4. Live streams and
DRM (SAMPLE-AES, FairPlay/Widevine key formats) are refused. DASH still goes to yt-dlp,
which is told to abort rather than skip a missing fragment. "Server busy" answers (HTTP
429/503, which streaming CDNs send when the connection count brushes their limit) make the
adaptive controller shed connections and are retried patiently instead of failing.

When a video offers a choice, fdl asks before downloading: the audio language (the system
language is preselected) and which subtitles to save. Subtitles are saved as separate files
next to the video (`<name>.<language>.vtt`, or `.srt` etc. as the site offers them), never
muxed in; segmented HLS WebVTT subtitles are joined into one file. An `add` message that
already carries `"audio"` / `"subs"` skips the question.

Streaming platforms often hand out one-time player URLs and only serve streams to the
browser session. The extension therefore records the HLS/DASH playlists (`.m3u8`/`.mpd`)
the player fetches and the Referer it sent, and offers that stream first (falling back to the
page); your cookies for those sites go to yt-dlp as a temporary 0600 cookies.txt that is
deleted when yt-dlp exits. DRM-protected players (Encrypted Media Extensions: Netflix,
Disney+, …) are detected and refused — fdl does not circumvent DRM.

**Torrents.** Magnet links and `.torrent` files (a link, a downloaded file, or a local path) are
downloaded with libtorrent inside the daemon (`rb_libtorrent-devel`; without it fdl still builds and
says so when you try). The extension takes over `magnet:` links on pages and `.torrent` downloads,
`fdl-gui <magnet>` and the Add dialog accept them too, and the desktop entry registers fdl for
`x-scheme-handler/magnet`. A torrent is a row like any other (queue, pause, remove with files); pausing
keeps libtorrent's resume data in `<config>/torrents/`, and it stops when complete (no seeding).
**One click.** The extension never asks for a quality: the in-page button, the popup's big
"Download video" button and the context menu just send the video, and with **Smart downloads**
on (the default; the big switch in the app's header, the tray menu and the extension popup)
fdl starts it at once - with the folder (and, for videos, quality/audio/subtitles) you chose
last time for that site, else the defaults. With it off, or when you add something by hand
(Add download, clipboard), one dialog asks for quality, audio, subtitles, name and folder, and
fdl remembers the answer. "Options > Forget what fdl has learned" wipes the memory.
Video files are named from the page: the content script reads the show/season/episode or movie
title from the page's structured data, meta tags and headings ("Show - S02E05 - Episode name"),
not yt-dlp's numeric id. The theme follows the desktop (also GNOME's dark switch) or can be set
under Options.

## License

fdl is free software under the [GNU General Public License, version 3](LICENSE).
