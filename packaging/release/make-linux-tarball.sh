#!/usr/bin/env bash
# Builds fdl-<version>-linux-<arch>.tar.gz from a finished build.
#   packaging/release/make-linux-tarball.sh BUILD_DIR OUT_DIR
# Layout: fdl-<version>-linux-<arch>/{bin/, extension/, install.sh, *.in, fdl.desktop, VERSION}.
# It is what the self-updater installs (it runs the tarball's install.sh --update) and what a
# person unpacks and runs install.sh from.
set -euo pipefail
build="$(cd "${1:?usage: make-linux-tarball.sh BUILD_DIR OUT_DIR}" && pwd)"
mkdir -p "${2:?}"; out="$(cd "$2" && pwd)"
root="$(cd "$(dirname "$0")/../.." && pwd)"
version="$(head -n1 "$root/VERSION")"
arch="$(uname -m)"
name="fdl-$version-linux-$arch"
stage="$(mktemp -d)"; trap 'rm -rf "$stage"' EXIT
d="$stage/$name"
mkdir -p "$d/bin"
for b in fdl-gui fdl-daemon fdl-host fdl-cli; do
  src="$(find "$build" -type f -name "$b" -perm -u+x | head -n1)"
  [[ -n "$src" ]] || { echo "missing $b under $build" >&2; exit 1; }
  install -m755 "$src" "$d/bin/$b"
  strip --strip-unneeded "$d/bin/$b" 2>/dev/null || true
done
cp "$root/packaging/install.sh" "$root/packaging/extension-stores.txt" "$root/packaging/fdl.desktop" "$root"/packaging/com.fdl.host.*.json.in "$d/"
cp "$root/VERSION" "$d/VERSION"
python3 -I "$root/packaging/release/make-extension.py" --dir "$d/extension" "$root/extension" "$version"
[[ -f "$root/LICENSE" ]] && cp "$root/LICENSE" "$d/"
tar --sort=name --owner=0 --group=0 --numeric-owner -C "$stage" -czf "$out/$name.tar.gz" "$name"
echo "$out/$name.tar.gz"
