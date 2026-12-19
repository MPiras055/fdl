#!/usr/bin/env bash
# Per-user install for Linux (and macOS): binaries, desktop entry and native-messaging
# host manifests for Chrome, Chromium, Brave, Edge and Firefox.
#
#   packaging/install.sh [--build-dir DIR] [--prefix DIR] [--chrome-id ID]... [--flatpak-override] [--allow-debug] [--uninstall]
#                        [--deps | --no-deps] [--update]
#
# Two layouts: from a source tree (binaries found under --build-dir) and from a release
# tarball (bin/ next to this script: the tarball's own install.sh is this file). A release
# install leaves share/fdl/release-install behind, which is what lets fdl update itself.
#   --deps     also install what fdl needs to run (system libraries with the package manager,
#              yt-dlp and ffmpeg); asks before using sudo. Default in an interactive release install.
#   --no-deps  skip that.   --update  what the self-updater runs: no questions, no dependencies.
#
# Flatpak browsers get a wrapper that runs fdl-host outside the sandbox via flatpak-spawn.
# That needs the browser to be allowed to talk to org.freedesktop.Flatpak, which
# --flatpak-override grants (note: it lets the browser run commands outside its sandbox).
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
root="$(dirname "$here")"
build="$root/build"
prefix="$HOME/.local"
extra_ids=()
uninstall=0
flatpak_override=0
allow_debug=0
deps=auto
update=0

while [[ $# -gt 0 ]]; do
  case "$1" in
    --build-dir) build="$2"; shift 2 ;;
    --prefix) prefix="$2"; shift 2 ;;
    --chrome-id) extra_ids+=("$2"); shift 2 ;;
    --flatpak-override) flatpak_override=1; shift ;;
    --allow-debug) allow_debug=1; shift ;;
    --uninstall) uninstall=1; shift ;;
    --deps) deps=yes; shift ;;
    --no-deps) deps=no; shift ;;
    --update) update=1; deps=no; shift ;;
    -h|--help) sed -n '2,16p' "$0"; exit 0 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
done

# ---- dependencies (release installs) -------------------------------------------------------
# What a release binary needs at run time, by package manager. Best effort: names differ a
# little between releases; whatever is still missing is reported at the end.
install_dependencies() {
  local pm="" pkgs=() sudo=""
  [[ $EUID == 0 ]] || sudo="sudo"
  if command -v apt-get >/dev/null; then pm=apt
    pkgs=(libqt6widgets6 libqt6network6 libqt6gui6 libcurl4t64 libarchive13t64 libsqlite3-0 libssl3t64 libtorrent-rasterbar2.0t64 ffmpeg python3)
  elif command -v dnf >/dev/null; then pm=dnf
    pkgs=(qt6-qtbase qt6-qtbase-gui libcurl libarchive sqlite-libs openssl-libs rb_libtorrent ffmpeg-free python3)
  elif command -v pacman >/dev/null; then pm=pacman
    pkgs=(qt6-base curl libarchive sqlite openssl libtorrent-rasterbar ffmpeg python)
  elif command -v zypper >/dev/null; then pm=zypper
    pkgs=(libQt6Widgets6 libQt6Network6 libcurl4 libarchive13 libsqlite3-0 libopenssl3 libtorrent-rasterbar2_0 ffmpeg python3)
  fi
  if [[ -n "$pm" ]]; then
    local cmd
    case $pm in
      apt) cmd="$sudo apt-get install -y ${pkgs[*]}" ;;
      dnf) cmd="$sudo dnf install -y ${pkgs[*]}" ;;
      pacman) cmd="$sudo pacman -S --needed --noconfirm ${pkgs[*]}" ;;
      zypper) cmd="$sudo zypper install -y ${pkgs[*]}" ;;
    esac
    echo "fdl needs: ${pkgs[*]}"
    local answer=y
    if [[ $deps != yes || -t 0 ]]; then read -r -p "Install them now with: $cmd ? [Y/n] " answer || answer=n; fi
    if [[ -z "$answer" || "$answer" =~ ^[Yy] ]]; then $cmd || echo "(the package manager failed; install them yourself and run this again)" >&2
    else echo "skipped; run it yourself later: $cmd"; fi
  else
    echo "No known package manager: install Qt 6 (widgets, network), libcurl, libarchive, sqlite, openssl, libtorrent-rasterbar and ffmpeg yourself."
  fi
  # yt-dlp: one standalone file, checked against the checksums its release publishes. Optional: only media pages need it.
  if ! command -v yt-dlp >/dev/null && [[ ! -x "$bindir/yt-dlp" ]]; then
    local base="https://github.com/yt-dlp/yt-dlp/releases/latest/download" tmp
    tmp="$(mktemp -d)"
    if curl -fsSL "$base/yt-dlp_linux" -o "$tmp/yt-dlp_linux" && curl -fsSL "$base/SHA2-256SUMS" -o "$tmp/sums" &&
       (cd "$tmp" && grep " yt-dlp_linux\$" sums | sha256sum -c --status); then
      install -Dm755 "$tmp/yt-dlp_linux" "$bindir/yt-dlp"; echo "installed yt-dlp to $bindir/yt-dlp"
    else echo "could not fetch yt-dlp (video pages need it: https://github.com/yt-dlp/yt-dlp#installation)" >&2; fi
    rm -rf "$tmp"
  fi
}

bindir="$prefix/bin"
release=0
[[ -x "$here/bin/fdl-daemon" ]] && release=1
if [[ "$(uname)" == Darwin ]]; then
  chrome_dirs=("$HOME/Library/Application Support/Google/Chrome/NativeMessagingHosts"
               "$HOME/Library/Application Support/Chromium/NativeMessagingHosts"
               "$HOME/Library/Application Support/BraveSoftware/Brave-Browser/NativeMessagingHosts"
               "$HOME/Library/Application Support/Microsoft Edge/NativeMessagingHosts")
  firefox_dirs=("$HOME/Library/Application Support/Mozilla/NativeMessagingHosts")
else
  chrome_dirs=("$HOME/.config/google-chrome/NativeMessagingHosts"
               "$HOME/.config/chromium/NativeMessagingHosts"
               "$HOME/.config/BraveSoftware/Brave-Browser/NativeMessagingHosts"
               "$HOME/.config/microsoft-edge/NativeMessagingHosts")
  firefox_dirs=("$HOME/.mozilla/native-messaging-hosts")
fi

# Flatpak browsers: app id -> config dir inside ~/.var/app/<id>/config, and manifest flavour.
declare -A flatpak_cfg=(
  [org.chromium.Chromium]="chromium/NativeMessagingHosts:chrome"
  [com.google.Chrome]="google-chrome/NativeMessagingHosts:chrome"
  [com.brave.Browser]="BraveSoftware/Brave-Browser/NativeMessagingHosts:chrome"
  [com.microsoft.Edge]="microsoft-edge/NativeMessagingHosts:chrome"
  [org.mozilla.firefox]="../.mozilla/native-messaging-hosts:firefox"
)

if [[ $uninstall == 1 ]]; then
  rm -fv "$bindir/fdl-gui" "$bindir/fdl-daemon" "$bindir/fdl-host" "$bindir/fdl-cli" \
         "$HOME/.local/share/applications/fdl.desktop" "$prefix/share/fdl/release-install"
  rm -rf "$prefix/share/fdl/extension"
  for d in "${chrome_dirs[@]}" "${firefox_dirs[@]}"; do rm -fv "$d/com.fdl.host.json"; done
  for app in "${!flatpak_cfg[@]}"; do
    base="$HOME/.var/app/$app"
    [[ -d "$base" ]] || continue
    rm -fv "$base/config/${flatpak_cfg[$app]%%:*}/com.fdl.host.json" "$base/data/fdl/fdl-host-flatpak.sh"
  done
  exit 0
fi

# IDEs often (re)configure build/ as Debug; an unoptimized engine is several times slower.
[[ $release == 1 ]] && build=/nonexistent
build_type="$(sed -n 's/^CMAKE_BUILD_TYPE:STRING=//p' "$build/CMakeCache.txt" 2>/dev/null || true)"
if [[ "$build_type" == Debug && $allow_debug == 0 ]]; then
  echo "$build is a Debug build. Install an optimized one instead:" >&2
  echo "  cmake -B build-rel -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo && cmake --build build-rel" >&2
  echo "  packaging/install.sh --build-dir build-rel      (or pass --allow-debug)" >&2
  exit 1
fi

if [[ $release == 1 && $deps != no && ( $deps == yes || -t 0 ) ]]; then install_dependencies; fi

for b in fdl-gui fdl-daemon fdl-host fdl-cli; do
  if [[ $release == 1 ]]; then src="$here/bin/$b"
  else src="$(find "$build" -type f -name "$b" -perm -u+x | head -n1)"; fi
  [[ -n "$src" && -f "$src" ]] || { echo "missing $b - build first: cmake -B build -G Ninja && cmake --build build" >&2; exit 1; }
  # Beside the old file, then renamed over it: a running fdl keeps its old copy, nothing is half-written.
  install -Dm755 "$src" "$bindir/$b.new" && mv -f "$bindir/$b.new" "$bindir/$b"
done
if [[ $release == 1 ]]; then
  mkdir -p "$prefix/share/fdl"
  echo "$(cat "$here/VERSION" 2>/dev/null || echo unknown)" > "$prefix/share/fdl/release-install"
  if [[ -d "$here/extension" ]]; then
    rm -rf "$prefix/share/fdl/extension"; cp -r "$here/extension" "$prefix/share/fdl/extension"
  fi
fi

# Extension ids published in the stores (packaging/extension-stores.txt, next to this script or one level up).
store_chrome="" store_edge=""
for f in "$here/extension-stores.txt" "$root/packaging/extension-stores.txt"; do
  [[ -f "$f" ]] || continue
  while read -r kind id _; do
    [[ "$kind" == "#"* || -z "${id:-}" || ! "$id" =~ ^[a-p]{32}$ ]] && continue
    case "$kind" in chrome) store_chrome="$id"; extra_ids+=("$id") ;; edge) store_edge="$id"; extra_ids+=("$id") ;; esac
  done < "$f"
  break
done

origins=""
for id in "${extra_ids[@]}"; do origins+=", \"chrome-extension://$id/\""; done

render() {  # template -> stdout
  sed -e "s|@HOST_PATH@|$bindir/fdl-host|" -e "s|@EXTRA_ORIGINS@|$origins|" "$1"
}

for d in "${chrome_dirs[@]}"; do
  # Only for browsers that are installed (their config dir exists).
  [[ -d "$(dirname "$d")" ]] || continue
  mkdir -p "$d"
  render "$here/com.fdl.host.chrome.json.in" > "$d/com.fdl.host.json"
  echo "installed $d/com.fdl.host.json"
done
# Ask each Chromium-family browser to install the extension from its store (it still asks the person to enable it).
for d in "${chrome_dirs[@]}"; do
  [[ -d "$(dirname "$d")" ]] || continue
  id="$store_chrome"; url="https://clients2.google.com/service/update2/crx"
  if [[ "$d" == *microsoft-edge* || "$d" == *"Microsoft Edge"* ]]; then id="$store_edge"; url="https://edge.microsoft.com/extensionwebstorebase/v1/crx"; fi
  [[ -n "$id" ]] || continue
  ext="$(dirname "$d")/External Extensions"
  mkdir -p "$ext"
  printf '{ "external_update_url": "%s" }\n' "$url" > "$ext/$id.json"
  echo "installed $ext/$id.json"
done
for d in "${firefox_dirs[@]}"; do
  [[ -d "$(dirname "$d")" ]] || continue
  mkdir -p "$d"
  render "$here/com.fdl.host.firefox.json.in" > "$d/com.fdl.host.json"
  echo "installed $d/com.fdl.host.json"
done

# Flatpak browsers (Linux only).
flatpak_apps=()
if [[ "$(uname)" != Darwin ]] && command -v flatpak >/dev/null; then
  for app in "${!flatpak_cfg[@]}"; do
    base="$HOME/.var/app/$app"
    [[ -d "$base" ]] || continue
    dir="$base/config/${flatpak_cfg[$app]%%:*}"
    flavour="${flatpak_cfg[$app]##*:}"
    wrapper="$base/data/fdl/fdl-host-flatpak.sh"
    mkdir -p "$(dirname "$wrapper")" "$dir"
    cat > "$wrapper" <<WRAP
#!/bin/sh
# Runs fdl-host outside the browser's Flatpak sandbox.
exec flatpak-spawn --host "$bindir/fdl-host" "\$@"
WRAP
    chmod 755 "$wrapper"
    sed -e "s|@HOST_PATH@|$wrapper|" -e "s|@EXTRA_ORIGINS@|$origins|" \
        "$here/com.fdl.host.$flavour.json.in" > "$dir/com.fdl.host.json"
    echo "installed $dir/com.fdl.host.json (Flatpak $app)"
    flatpak_apps+=("$app")
    if [[ $flatpak_override == 1 ]]; then
      flatpak override --user --talk-name=org.freedesktop.Flatpak "$app"
      echo "granted $app access to org.freedesktop.Flatpak"
    fi
  done
fi

if [[ "$(uname)" != Darwin ]]; then
  install -Dm644 "$here/fdl.desktop" "$HOME/.local/share/applications/fdl.desktop"
  command -v update-desktop-database >/dev/null && update-desktop-database "$HOME/.local/share/applications" || true
fi

if [[ ${#flatpak_apps[@]} -gt 0 && $flatpak_override == 0 ]]; then
  echo
  echo "Flatpak browsers found: ${flatpak_apps[*]}"
  echo "They can only start fdl after allowing it (lets the browser run host commands):"
  for app in "${flatpak_apps[@]}"; do
    echo "  flatpak override --user --talk-name=org.freedesktop.Flatpak $app"
  done
  echo "or re-run this script with --flatpak-override. Then restart the browser."
fi

extdir="$root/extension"; [[ $release == 1 ]] && extdir="$prefix/share/fdl/extension"
[[ $update == 1 ]] && exit 0  # the updater needs no instructions
cat <<MSG

Done. Binaries are in $bindir (make sure it is on your PATH).
Next, load the extension from: $extdir
  Chrome/Chromium: chrome://extensions -> Developer mode -> Load unpacked
  Firefox:         about:debugging#/runtime/this-firefox -> Load Temporary Add-on -> manifest.json
                   (then allow "Access your data for all websites" in the add-on's permissions)
MSG
