# Releasing fdl, and how installed copies update themselves

Status (22 December 2026): CI builds and tests Linux and Windows. The release workflow also installs
the Windows setup on a real Windows machine, updates over a running copy and uninstalls it. Section 7
lists what is still unproven.

## 1. What a release contains

Pushing a tag `v<VERSION>` (the `VERSION` file at the repository root is the only place the
version lives) makes `.github/workflows/release.yml` build and attach:

| File | For |
|---|---|
| `fdl-<v>-windows-x64-setup.exe` | Windows installer (per user, no administrator rights) |
| `fdl-<v>-windows-x64-portable.zip` | Windows, unpack and run (does not self-update) |
| `fdl-<v>-linux-x86_64.tar.gz` | Linux: `install.sh` inside; also what the self-updater installs |
| `fdl-extension-<v>-chromium.zip` | Chrome/Edge/Brave/…: manual install (keeps the fixed key = the id the host trusts) |
| `fdl-extension-<v>-chromium-store.zip` | the same without the `key`, for the Chrome Web Store / Edge Add-ons upload |
| `fdl-extension-<v>-firefox.xpi` + `updates.json` | Firefox add-on, signed on AMO (unlisted); Firefox polls `updates.json` for new versions. Without AMO credentials an `…-firefox-unsigned.xpi` is attached instead |
| `SHA256SUMS`, `SHA256SUMS.sig` | checksums of all of the above, and their Ed25519 signature |

`ci.yml` builds and tests every push (Linux: whole `ctest`; Windows: build + unit tests).

## 2. One-time setup

1. **Signing key** (the updater refuses to install anything not signed with it):
   `packaging/release/gen-signing-key.sh ~/keys` → commit `packaging/update-pubkey.txt`
   (public, compiled into fdl) and `gh secret set FDL_UPDATE_SIGNING_KEY < ~/keys/fdl-release-key.pem`.
   The repository must be public: installed copies ask GitHub without an account. Lose the private key and installed copies can never update again: back it up. Without a key
   in the repository fdl still *announces* releases but only opens the download page.
2. **Firefox signing** (optional): AMO API credentials as secrets `AMO_JWT_ISSUER` and
   `AMO_JWT_SECRET` (addons.mozilla.org → Developer Hub → API keys). Release Firefox only loads signed add-ons.
3. **Store listings** (optional, the only way to install into Chrome/Edge without the person
   doing anything by hand): publish the `-store.zip` to the Chrome Web Store and Edge Add-ons,
   then put the ids in `packaging/extension-stores.txt`. The installers then tell the browsers
   to install from the store and the native host accepts those ids. Chrome and Edge do **not**
   install extensions from anywhere else on ordinary (unmanaged) computers; this is a browser rule.
4. **Licence:** GPL-3.0 (`LICENSE`, copied into the packages).
5. **Windows code signing** (optional but recommended): an unsigned installer shows SmartScreen's
   "unknown publisher" warning. Sign `setup.exe` in the workflow when you have a certificate
   (or Azure Trusted Signing); nothing in the updater depends on it, its own check is the Ed25519 one.

## 3. Making a release

```
echo 1.2.3 > VERSION          # and commit it
git tag v1.2.3 && git push origin main v1.2.3
```
The workflow fails at once if the tag and `VERSION` disagree. A tag with a dash (`v1.3.0-rc.1`) is
published as a pre-release, which the updater ignores (it asks GitHub for the *latest* release).

**Dry run:** `gh workflow run release.yml` builds and tests every file without publishing (they are attached to the
run). Do this before tagging.

## 4. How the updater works

* **When:** 45 s after the daemon starts, at most once a day (setting "Check for new versions…",
  Options → *Check for updates* asks at once). One request to `api.github.com`; nothing else is sent.
* **What it trusts:** `SHA256SUMS.sig` must verify against the public key compiled in, and the
  installer's SHA-256 must be the one in the signed list. A hijacked download, a swapped asset or
  a tampered list is refused (tested: wrong key, edited list, modified file, no key).
* **Windows:** runs the downloaded `setup.exe` silently (`/VERYSILENT /CLOSEAPPLICATIONS
  /RESTARTAPPLICATIONS`); it stops the running fdl, replaces the files and starts fdl again in the tray. Per-user
  install location, so no UAC prompt.
* **Linux:** unpacks the tarball and runs its `install.sh --update --prefix <where fdl is>`,
  which renames new binaries over the old ones (running copies are unaffected). The window then asks to restart.
* **Where it will not replace itself** (it shows the release page instead): Flatpak, a distribution
  package, a developer's own `install.sh` from a build tree (no `share/fdl/release-install` marker),
  a folder that is not writable, a release without signed sums, a build without a key.
* **The extension:** store versions update through the browser; Firefox through `updates.json`;
  a hand-loaded copy is replaced with the app's update (`share/fdl/extension` / `{app}\extension`)
  but the browser must be told to reload it (the person's click).

## 5. What the installers set up

| | Windows setup | Linux `install.sh` (tarball) |
|---|---|---|
| Programs | `%LOCALAPPDATA%\Programs\fdl` | `~/.local/bin` (`--prefix`) |
| Libraries | Qt + runtime bundled | installed with the package manager after asking (apt, dnf, pacman, zypper) |
| yt-dlp | downloaded to `tools\`, checked against the checksums yt-dlp publishes | standalone binary into `~/.local/bin`, same check |
| ffmpeg | downloaded to `tools\` (gyan.dev essentials, checked against its published SHA-256) | package manager |
| Browser host | HKCU keys for Chrome, Chromium, Edge, Brave, Vivaldi, Firefox | manifests in each installed browser's config folder, Flatpak browsers via a wrapper |
| Extension | store install if ids are known; signed Firefox add-on into each profile; otherwise a guide page (`INSTALL.html`) | store install through each browser's `External Extensions` folder if ids are known; otherwise the folder to load by hand |
| Other | optional start at sign-in, uninstaller removes registry keys | `.desktop` entry (magnet, .torrent) |

Opera and any browser not listed read the host from the Chrome location or need their own key: add a line
to the `[Registry]` section of `packaging/windows/fdl.iss` (Linux: `chrome_dirs` in `install.sh`).

## 6. Decisions that are yours

* Whether to publish to the Chrome Web Store / Edge Add-ons / AMO (needs accounts, and a
  one-time developer fee for Chrome); a Windows signing certificate; whether a macOS build is wanted
  (not built: needs a Mac runner, signing and notarisation — see `docs/SHIPPING.md`).
* Binary compatibility on Linux: the tarball is built on Ubuntu 24.04 and links the system's Qt 6, so it
  needs a distribution at least that recent. A Flatpak or AppImage would remove that limit.

## 7. What is verified, and what is not

Verified on every release run: the Linux `ctest` suite; the Windows unit tests; and on a Windows Server
2022 runner (`packaging/windows/smoke-test.ps1`): silent install, yt-dlp and ffmpeg downloads, host
registration for six browsers, a native-messaging round trip, daemon and window start, install over a
running copy, uninstall without leftovers. The updater's logic is tested against a local stand-in for
GitHub (`tests/update/updater_e2e.cpp`), including every refusal.

Not verified:
1. A real update from one published release to the next, started from inside fdl, on either system.
2. The extension talking to fdl from a real browser on Windows, and actual downloads there (the
   integration tests run on Linux only).
3. Installing the extension from a store (needs the listings), and the Firefox add-on once signed.
4. Windows 10/11 desktops: SmartScreen, antivirus, notifications.
5. BitTorrent on Windows: not included in that build (magnet links are refused with a message).
