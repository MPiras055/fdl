#!/usr/bin/env bash
# Per-user install for Linux (and macOS): binaries, desktop entry and native-messaging
# host manifests for Chrome, Chromium, Brave, Edge and Firefox.
#
#   packaging/install.sh [--build-dir DIR] [--prefix DIR] [--chrome-id ID]... [--flatpak-override] [--allow-debug] [--uninstall]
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

while [[ $# -gt 0 ]]; do
  case "$1" in
    --build-dir) build="$2"; shift 2 ;;
    --prefix) prefix="$2"; shift 2 ;;
    --chrome-id) extra_ids+=("$2"); shift 2 ;;
    --flatpak-override) flatpak_override=1; shift ;;
    --allow-debug) allow_debug=1; shift ;;
    --uninstall) uninstall=1; shift ;;
    -h|--help) sed -n '2,10p' "$0"; exit 0 ;;
    *) echo "unknown option: $1" >&2; exit 2 ;;
  esac
done

bindir="$prefix/bin"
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
         "$HOME/.local/share/applications/fdl.desktop"
  for d in "${chrome_dirs[@]}" "${firefox_dirs[@]}"; do rm -fv "$d/com.fdl.host.json"; done
  for app in "${!flatpak_cfg[@]}"; do
    base="$HOME/.var/app/$app"
    [[ -d "$base" ]] || continue
    rm -fv "$base/config/${flatpak_cfg[$app]%%:*}/com.fdl.host.json" "$base/data/fdl/fdl-host-flatpak.sh"
  done
  exit 0
fi

# IDEs often (re)configure build/ as Debug; an unoptimized engine is several times slower.
build_type="$(sed -n 's/^CMAKE_BUILD_TYPE:STRING=//p' "$build/CMakeCache.txt" 2>/dev/null || true)"
if [[ "$build_type" == Debug && $allow_debug == 0 ]]; then
  echo "$build is a Debug build. Install an optimized one instead:" >&2
  echo "  cmake -B build-rel -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo && cmake --build build-rel" >&2
  echo "  packaging/install.sh --build-dir build-rel      (or pass --allow-debug)" >&2
  exit 1
fi

for b in fdl-gui fdl-daemon fdl-host fdl-cli; do
  src="$(find "$build" -type f -name "$b" -perm -u+x | head -n1)"
  [[ -n "$src" ]] || { echo "missing $b in $build - build first: cmake -B build -G Ninja && cmake --build build" >&2; exit 1; }
  install -Dm755 "$src" "$bindir/$b"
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

cat <<MSG

Done. Binaries are in $bindir (make sure it is on your PATH).
Next, load the extension from: $root/extension
  Chrome/Chromium: chrome://extensions -> Developer mode -> Load unpacked
  Firefox:         about:debugging#/runtime/this-firefox -> Load Temporary Add-on -> manifest.json
                   (then allow "Access your data for all websites" in the add-on's permissions)
MSG
