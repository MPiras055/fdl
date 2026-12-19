#!/usr/bin/env bash
# Writes SHA256SUMS (+ SHA256SUMS.sig) for every release file in DIR. The signing key comes from
# the environment (a PEM, as the GitHub secret holds it) and never touches the disk unprotected.
#   FDL_UPDATE_SIGNING_KEY="$(cat key.pem)" packaging/release/sign-sums.sh DIR
# Without a key only SHA256SUMS is written (the updater then treats the release as manual).
set -euo pipefail
dir="${1:?usage: sign-sums.sh DIR}"
cd "$dir"
rm -f SHA256SUMS SHA256SUMS.sig
files=()
for f in *; do [[ -f "$f" ]] && files+=("$f"); done
sha256sum "${files[@]}" > SHA256SUMS
if [[ -n "${FDL_UPDATE_SIGNING_KEY:-}" ]]; then
  key="$(mktemp)"; trap 'rm -f "$key"' EXIT
  chmod 600 "$key"; printf '%s\n' "$FDL_UPDATE_SIGNING_KEY" > "$key"
  openssl pkeyutl -sign -inkey "$key" -rawin -in SHA256SUMS -out SHA256SUMS.sig
  [[ "$(stat -c %s SHA256SUMS.sig)" == 64 ]] || { echo "signature has the wrong size" >&2; exit 1; }
  echo "signed SHA256SUMS"
else
  echo "FDL_UPDATE_SIGNING_KEY not set: SHA256SUMS is not signed" >&2
fi
