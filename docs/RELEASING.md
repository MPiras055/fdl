# Releasing fdl, and how installed copies update themselves

Status (19 December 2026): everything below is written; the **Linux** side is tested here
(updater end-to-end test, tarball install, signing round trip). The **Windows** installer, the
GitHub workflows and the Windows build have **never run** — there is no Windows machine or
CI run behind them yet. Section 7 lists what to check first.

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
   Lose the private key and installed copies can never update again: back it up. Without a key
   in the repository fdl still *announces* releases but only opens the download page.
2. **Firefox signing** (optional): AMO API credentials as secrets `AMO_JWT_ISSUER` and
   `AMO_JWT_SECRET` (addons.mozilla.org → Developer Hub → API keys). Release Firefox only loads signed add-ons.
3. **Store listings** (optional, the only way to install into Chrome/Edge without the person
   doing anything by hand): publish the `-store.zip` to the Chrome Web Store and Edge Add-ons,
   then put the ids in `packaging/extension-stores.txt`. The installers then tell the browsers
   to install from the store and the native host accepts those ids. Chrome and Edge do **not**
   install extensions from anywhere else on ordinary (unmanaged) computers; this is a browser rule.
4. **A LICENSE file** (none exists yet; it is copied into the packages when present).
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

## 4. How the updater works

* **When:** 45 s after the daemon starts, at most once a day (setting "Check for new versions…",
  Options → *Check for updates* asks at once). One request to `api.github.com`; nothing else is sent.
* **What it trusts:** `SHA256SUMS.sig` must verify against the public key compiled in, and the
  installer's SHA-256 must be the one in the signed list. A hijacked download, a swapped asset or
  a tampered list is refused (tested: wrong key, edited list, modified file, no key).
* **Windows:** runs the downloaded `setup.exe` silently (`/VERYSILENT /CLOSEAPPLICATIONS
  /RESTARTAPPLICATIONS`); it closes the running fdl, replaces the files and starts fdl again. Per-user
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
| Other | `magnet:` handler, optional start at sign-in, uninstaller removes registry keys | `.desktop` entry (magnet, .torrent) |

Opera and any browser not listed read the host from the Chrome location or need their own key: add a line
to the `[Registry]` section of `packaging/windows/fdl.iss` (Linux: `chrome_dirs` in `install.sh`).

## 6. Decisions that are yours

* The licence; whether to publish to the Chrome Web Store / Edge Add-ons / AMO (needs accounts, and a
  one-time developer fee for Chrome); a Windows signing certificate; whether a macOS build is wanted
  (not built: needs a Mac runner, signing and notarisation — see `docs/SHIPPING.md`).
* Binary compatibility on Linux: the tarball is built on Ubuntu 24.04 and links the system's Qt 6, so it
  needs a distribution at least that recent. A Flatpak or AppImage would remove that limit.

## 7. What is verified, and what to check first

Verified here: version plumbing; Ed25519 verification against signatures made by the `openssl`
command line (the form the workflow produces); the updater against a local stand-in for GitHub
(`tests/update/updater_e2e.cpp`: up to date, no release, odd answers, manual cases, every refusal, the
good path); tarball creation and a release-style install into a clean home, with marker, manifests, store
extension files and a re-run as `--update`; syntax of both workflow files.

Not verified — first things to look at on the first CI run:
1. The Windows build (vcpkg manifest, `LibArchive`/curl packages, `windeployqt`, `/ENTRY:mainCRTStartup`,
   the new `Notify.cpp`).
2. `iscc` compiling `fdl.iss` (the Pascal `[Code]` section was written without a compiler).
3. The installer on a clean Windows 11 VM: registry keys, `tools\` downloads, uninstall leaves nothing behind.
4. An update from release N to N+1 on both systems, run against a real GitHub release (use a pre-release
   tag in a scratch repository and point `-DFDL_UPDATE_REPO` at it).
5. Whether Chrome honours the per-user `Software\Google\Chrome\Extensions\<id>` registry key and Linux
   `External Extensions` folder for a store extension on your Chrome version (documented behaviour, not tried).
