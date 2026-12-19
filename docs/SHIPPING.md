# Shipping fdl — plan (draft, 25 November 2026)

Goal: a download manager a stranger can install in two minutes on Linux, macOS or Windows,
connect to their browser (Chrome-family or Firefox first, others later) and trust. This is a
plan to argue with, not a commitment; section 8 lists the decisions I need from you.

## 1. Where we are

| Area | State |
|---|---|
| Core engine (`fdl_core`) | Qt-free C++20; POSIX and Win32 platform layers exist; Windows `File::saveCopy` is a stub. |
| Daemon / service | Qt Core+Network only, headless. Notifications and "show in folder": Linux real, macOS written (`osascript`), **Windows stubs** (TODOs in `service/src/platform/win32/Notify.cpp`). |
| GUI | Qt Widgets, own theme (dark/light + accents), tray, i18n-ready (`tr()` everywhere, no translations yet). Tested on Fedora/GNOME/Wayland only. |
| Native host | `fdl-host` (stdio JSON). Installer scripts: `install.sh` (Linux/macOS, incl. Flatpak browser wrappers via `flatpak-spawn`), `install.ps1` (Windows, unverified). |
| Extension | One MV3 codebase; `manifest.json` already has a Firefox `gecko` block and both `service_worker`/`scripts`. Loaded unpacked only; fixed development key. |
| Torrents | libtorrent, optional at build time. |
| Packaging / CI / signing / updates | **None.** No LICENSE file, no `.github`, no release artifacts. |
| Dependencies at run time | `yt-dlp` and `ffmpeg` found on `PATH` (media features). |

The architecture is already the right shape for shipping: a headless daemon (engine) + thin
clients (window, browser host). Most of the work is packaging, platform polish and trust, not
engine work.

## 2. Principles

1. **The extension is the product's front door.** Most people will meet fdl in their browser;
   install-to-first-download must work without reading docs.
2. **Fail open.** If fdl is missing or broken, the browser downloads normally (already true).
3. **No telemetry.** Crash reports only with explicit opt-in.
4. **One code path, thin platform shims.** New OS or browser = a new shim, not a fork.
5. **Never bundle what we can't redistribute cleanly** (see licences, section 7).

## 3. Platform plan

### Linux (primary; furthest along)
* **Artifacts:** (a) Flatpak (`io.github.<org>.fdl`) — the broadest reach and the only way to
  sandbox sanely; (b) AppImage for people who refuse Flatpak; (c) RPM/DEB from CPack for
  distro-minded users; (d) Arch AUR + Nix are community-contributed later.
* **Native messaging from a Flatpak app to a host:** the browser (native or Flatpak) must launch
  `fdl-host`. For native browsers, the host manifest in `~/.config/<browser>/NativeMessagingHosts/`
  points at a launcher; for Flatpak browsers the wrapper uses `flatpak-spawn --host` (needs the
  `org.freedesktop.Flatpak` talk-name override, which `install.sh` already explains). A Flatpak
  *fdl* needs the reverse: a tiny `fdl-host` launcher using `flatpak run --command=fdl-host`.
  This is the hardest Linux piece; prototype it first.
* **GNOME:** no tray without the AppIndicator extension. Design the window so the tray is
  optional (already mostly true); use XDG portals for the file chooser, notifications
  (`org.freedesktop.portal.Notification`) and "open in folder" (`FileManager1.ShowItems`, done).
* **Wayland:** a window cannot raise itself; the notification-click workaround stays. A tiny
  optional GNOME Shell extension could do it properly (later, optional).
* **Autostart:** `~/.config/autostart` entry or a systemd user unit for the daemon (idle quit
  already exists, so on-demand start from the host is enough; autostart is only for the tray).
* **Done when:** a fresh Fedora and Ubuntu VM install the Flatpak, add the extension, and a
  download from a Flatpak Chrome and a native Firefox lands in fdl.

### macOS
* **Artifacts:** a universal (arm64+x86_64) `fdl.app` in a signed, notarised `.dmg`; Homebrew cask
  later. Needs an Apple Developer account (99 USD/yr) — decision for you.
* **Shape:** the app bundle holds `fdl-gui`, `fdl-daemon`, `fdl-host`; menu-bar item instead of a
  tray; `LSUIElement` for the helper; login item via `SMAppService`.
* **Native messaging** manifests go to `~/Library/Application Support/<browser>/NativeMessagingHosts/`
  and must point inside the signed bundle. Gatekeeper/notarisation applies to the host binary too.
* **Missing code:** native notifications (currently `osascript`; move to `UNUserNotificationCenter`
  — needs the bundle), reveal in Finder (`open -R`, trivial), Mac-style menus/shortcuts (`Cmd+,`,
  `Cmd+Q` quits the window but not the daemon), dock icon behaviour, dark-mode follow (Qt does it).
* **Safari:** not a quick port. Safari extensions are App Extensions inside the app, and they
  cannot spawn arbitrary native hosts; they talk to their containing app (XPC / app group).
  Plan: treat Safari as phase 4, via the localhost channel in section 5.
* **Done when:** a clean macOS VM (no developer tools) installs the dmg, Chrome and Firefox
  connect, notifications and Reveal in Finder work.

### Windows
* **Artifacts:** an installer (WiX MSI or Inno Setup; MSIX later for the Store) plus a portable
  zip. Code signing certificate (OV ~100–300 USD/yr, or Azure Trusted Signing) — SmartScreen will
  warn loudly on unsigned binaries; decision for you.
* **Native messaging** uses the registry (`HKCU\Software\Google\Chrome\NativeMessagingHosts\…`,
  same for Edge, Brave, Firefox), written by the installer (`install.ps1` has a first version).
* **Missing code:** toast notifications (WinRT `ToastNotification`, or the Qt tray balloon as a
  first version), `ShellExecuteW`/`explorer /select,`, `File::saveCopy`, console-less
  `fdl-host`/`fdl-daemon` (`WIN32` subsystem), process-group kill for yt-dlp (`ProcessGroup.cpp`
  exists), long-path and reserved-name sanitising (`CON`, `NUL`…), case-insensitive collisions.
* **Done when:** Windows 11 VM: install, Edge+Chrome+Firefox connect, a download, a resume after
  reboot, uninstall leaves nothing behind (registry keys included).

### Build and CI (one workflow, three runners)
* GitHub Actions matrix: `ubuntu` (Flatpak build container), `macos-14` (arm64) + cross x86_64,
  `windows-2022`; vcpkg manifest with a binary cache (`vcpkg.json` exists; add `libtorrent`,
  `qtbase` features for the target). Run `ctest` on all three (the e2e tests are headless);
  `media_e2e` skipped where ffmpeg is absent.
* Release workflow on a tag: build, sign, notarise, upload artifacts + checksums, build the
  extension zips (section 5), draft a GitHub release.
* Static analysis (`clang-tidy`, already configured) and `-Wall -Wextra` as warnings-as-errors for
  new code; ASan/UBSan job for the unit tests.

## 4. Making the UI suitable for a larger public

What a first-time, non-technical user needs that a developer-built UI usually lacks:

1. **First-run experience (1 screen, skippable):** "Where should downloads go?" (default
   Downloads), "Connect your browser" with a button per detected browser that opens the right
   store page or installs the native-messaging manifest, a live "connected ✓" indicator (the host
   `ping` already exists), and a test download. Today the user must run a script and load an
   unpacked extension — this is the single biggest gap.
2. **A "health" panel instead of silent failure:** engine running, browser connected, yt-dlp /
   ffmpeg found (with a "Install / Update" action), disk space, port for torrents reachable. One place
   to answer "why doesn't it work?" (also the first thing support will ask for; add "Copy
   diagnostics" with versions and no URLs).
3. **Basic vs Advanced settings.** Keep ~6 settings on the first page (folder, speed limit,
   simultaneous downloads, smart mode, start on login, theme); the rest (connections, retries,
   proxy, checksums, categories) behind "Advanced". The Settings dialog today lists everything.
4. **Plain language everywhere:** the error rewrite (`explainError`) is a start; do the same
   pass over every dialog and notification; add "What can I do?" actions to failed rows (Retry,
   Start over, Open page, Copy link).
5. **Empty states and onboarding hints:** an empty list should say how to add (paste a link,
   click a video's button, drop a file), not show a blank table.
6. **Accessibility:** keyboard-only operation (tab order, shortcuts listed), accessible names on
   icon-only buttons (the toolbar), contrast checked for all accents in both themes, respect
   system font size / HiDPI / reduced motion; screen-reader pass on at least NVDA (Win) and
   VoiceOver (mac). Qt Widgets accessibility is decent but only if names are set.
7. **Localisation:** `tr()` is used throughout; add `lupdate`/`lrelease` to the build, Weblate or
   Crowdin later; ship English + a few translations by community. Extension strings go through
   `_locales/` (`chrome.i18n`), not hard-coded.
8. **Native look per OS without three UIs:** keep one Qt Widgets UI, but follow platform
   conventions in the shell: menu bar on macOS, tray + toasts on Windows, portals on Linux,
   platform default fonts and (optionally) a "match system accent" option. Avoid a full custom
   style if it fights the platform (the current dark theme is custom: add a "System" theme that
   defers to the platform style for people who want that).
9. **Scheduling, speed profiles, post-download actions** (the features IDM users expect:
   shutdown when done, run antivirus) — see ROADMAP F-items; schedule first.
10. **Trust surfaces:** an About box with version, licences (required by LGPL/BSD notices), a
    changelog, and an in-app update notice (section 6). A privacy statement that matches reality
    (the extension reads page content only on pages with video; cookies go only to the local app).

## 5. Browsers and extensibility

**Today:** one source tree (`extension/`) that runs unpacked in Chrome and (with the `gecko`
block) Firefox. `api = browser ?? chrome` is already abstracted.

**Target structure:**
```
extension/
  src/          shared code: background, content, popup (no browser checks except via shim)
  shim/         tiny per-engine differences (downloads UI hiding, alarms, action API)
  manifests/    chromium.json, firefox.json, (safari later)
  build.py      assembles dist/chrome.zip, dist/firefox.zip, dist/edge.zip ...
```
Differences to handle in shims/manifests:

| Browser family | Notes |
|---|---|
| Chrome, Chromium, Brave, Vivaldi, Opera, Arc | Same MV3 build. Differences: native-messaging directory and **extension id** per store (allow-list in the host manifest, `allowed_origins`), Opera uses its own store. One zip, several store listings. |
| Edge | Chromium build; Edge Add-ons store; host manifest path/registry differs. |
| Firefox | `background.scripts` (no service worker before MV3 parity), host manifest uses `allowed_extensions` with the gecko id; **no `downloads.setUiOptions`** (the popup can't hide the download bubble — fall back to cancelling and re-issuing, as now); `webRequest` blocking differs. AMO review requires source for minified code (we ship plain JS) and clear permission justification. |
| Safari | App Extension in the app bundle; no direct native host → needs the loopback channel below. Later. |
| Sandboxed browsers (Flatpak, Snap) | Handled by the wrapper scripts; document per distro. |

**A second transport (needed for Safari, and a safety net elsewhere):** a loopback WebSocket
or HTTP endpoint on `127.0.0.1` with a per-install random token, served by the daemon, used when
native messaging isn't available. Design it carefully (token pairing shown in the app,
`Origin` checks, no CORS wildcard, rate limits) because a local web server is an attack surface;
native messaging stays the default because the browser vouches for the caller.

**Store compliance (this decides whether we can publish at all):**
* Chrome Web Store: "single purpose" (download management — fine), and
  `<all_urls>` + `webRequest` + `cookies` + `tabs` need individual justifications; the video
  button content script runs on every page, so expect scrutiny. Reduce where possible: make the
  button's content script optional (registered dynamically after the user turns the feature on,
  `optional_host_permissions`), and request `cookies` per host when used.
* Review times and rejections are routine; plan a week per store per release.
* Replace the development `key` in the manifest with the store-assigned id before publishing;
  keep both ids in the native-host allow-list during the transition.

**Protocol:** the host/daemon JSON protocol gets an explicit version and capability list
(`ping` returns them) so an updated extension can talk to an older app and vice versa — essential
once the two update on different schedules (store vs installer).

## 6. Updates, support, safety

* **Updates:** Linux via Flatpak/repos; Windows and macOS: Sparkle (mac) / WinSparkle or a simple
  "new version" check against GitHub releases (opt-out, no identifiers sent). The extension
  updates through its store. `yt-dlp` needs its own updater (sites break weekly): an in-app
  "Update yt-dlp" using its `-U`, or downloading releases to the app data dir.
* **Crash handling:** opt-in minidumps (Crashpad/Breakpad) later; until then a "Copy diagnostics"
  button and a log file in the data dir with rotation.
* **Data safety:** the database (`fdl.db`) gets versioned migrations and a backup before one runs;
  downloads' temp files already survive crashes (resume data).
* **Security review before 1.0:** the native host and daemon socket (who may connect: same user
  only — verify file modes on the socket), path handling (`sanitizeFileName` tests, `..`, absolute
  paths from the web), URL schemes the host will open, the loopback transport, cookie handling
  (0600 temp files — exists), and the torrent port.

## 7. Licensing and dependencies (check before publishing)

| Component | Licence | Implication |
|---|---|---|
| fdl itself | **undecided** | Pick one (GPLv3 suits a community tool and is compatible with everything below; MIT/Apache keeps options open for a commercial edition). A `LICENSE` file is required before any store listing. |
| Qt 6 | LGPLv3 | Dynamic linking, ship licence text and allow relinking; or buy a commercial licence. Static builds complicate this. |
| libcurl, OpenSSL 3, SQLite, nlohmann/json, libtorrent, libarchive | MIT/curl, Apache-2, public domain, MIT, BSD, BSD | Notices in the About box. |
| FFmpeg | LGPL/GPL depending on build | Do **not** bundle; detect the user's, or offer a guided download. Bundling a GPL build forces GPL on the package. |
| yt-dlp | Unlicense | Can be bundled or downloaded; sites' terms are the user's concern. |
| Widevine/DRM | — | fdl refuses DRM streams (already so); keep that statement in the docs. |
| `prism/` (MIT review material) | MIT | Keep out of the shipped repo or keep the notice. |

The name "fdl" is a placeholder: check trademark/store-name clashes before building a brand.

## 8. Phases

| Phase | Content | Size | Exit criterion |
|---|---|---|---|
| **S0 Housekeeping** | LICENSE, third-party notices, version 0.9 scheme, repo cleanup (`prism/`, `FlameGraph/`, build dirs out of git), CONTRIBUTING, issue templates | S | repo is publishable |
| **S1 CI** | Actions matrix building and testing on Linux/mac/Windows; vcpkg cache; sanitizer job | M | green on 3 OSes (this will expose the Windows/mac gaps) |
| **S2 Linux release** | Flatpak + AppImage, host launcher for Flatpak↔browser, first-run wizard v1 (Linux), health panel | L | clean-VM install test passes |
| **S3 Extension for stores** | restructure + `build.py`, `_locales`, permission reduction, versioned protocol, store assets and privacy policy, submit Chrome+Firefox+Edge | M | listings approved |
| **S4 Windows** | toasts, shell integration, installer + registry, signing, SmartScreen reputation | L | Windows VM test passes |
| **S5 macOS** | bundle, sign/notarise, menu bar, notifications, Reveal, dmg | L | macOS VM test passes |
| **S6 UI for everyone** | basic/advanced settings, empty states, accessibility pass, translations pipeline, "System" theme, scheduling | L | usability test with 5 non-technical users |
| **S7 Hardening** | security review, updater, crash opt-in, fuzz the playlist/torrent/URL parsers | M | external review done |
| **S8 Safari / loopback transport** | App Extension + token-paired local channel | L | optional |

S0–S3 can start now and need nothing from you but decisions; S4/S5 need accounts and
certificates. Suggested first slice if you want visible progress fast: **S0 → S1 → first-run
wizard + extension build script**, because CI will reveal how far Windows/macOS really are,
and the wizard + packaged extension are what turn "works on my machine" into "works for others".

## 9. Decisions I need from you

1. **Licence** for fdl (GPLv3 / MIT / Apache-2.0 / other) and the public **name** (keep "fdl"?).
2. Which platforms are in scope for a first public release: Linux only, or Linux + Windows, or all three?
3. Budget for **signing**: Apple Developer (99 USD/yr), a Windows certificate or Azure Trusted Signing.
4. Distribution: GitHub releases only, or also the Chrome/Firefox/Edge stores (needs developer accounts: Chrome 5 USD once, Mozilla free, Edge free)?
5. Are **yt-dlp and ffmpeg** features core (guided installer) or optional extras?
6. Do you want a hosted site/docs and an update server, or keep everything on GitHub?
7. Support for **Safari** and the loopback transport: now, later, never?
