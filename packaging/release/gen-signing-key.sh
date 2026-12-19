#!/usr/bin/env bash
# Makes the Ed25519 key pair that signs fdl releases (once per project, see docs/RELEASING.md).
#   packaging/release/gen-signing-key.sh [OUT_DIR]
# Writes OUT_DIR/fdl-release-key.pem (PRIVATE: store it as the GitHub Actions secret
# FDL_UPDATE_SIGNING_KEY, then delete the file or keep it in a password manager) and
# packaging/update-pubkey.txt (public: commit it; it is built into every fdl that can self-update).
set -euo pipefail
out="${1:-$PWD}"
here="$(cd "$(dirname "$0")" && pwd)"
pem="$out/fdl-release-key.pem"
[[ -e "$pem" ]] && { echo "$pem exists: refusing to overwrite a signing key" >&2; exit 1; }
umask 077
openssl genpkey -algorithm ed25519 -out "$pem"
pub="$(openssl pkey -in "$pem" -pubout -outform DER | tail -c 32 | od -An -tx1 | tr -d ' \n')"
[[ ${#pub} == 64 ]] || { echo "could not read the public key" >&2; exit 1; }
echo "$pub" > "$here/../update-pubkey.txt"
echo "Private key: $pem"
echo "Public key:  $pub  (written to packaging/update-pubkey.txt: commit it)"
echo
echo "Next: gh secret set FDL_UPDATE_SIGNING_KEY < $pem"
