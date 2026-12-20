#!/usr/bin/env bash
# usage: APP_UPDATE_SIGNING_KEY=<PEM> Scripts/release-checksums-signature.sh sign DIR
#        Scripts/release-checksums-signature.sh verify DIR
# DIR/SHA256SUMS.txt.sig is "<key id> <base64 DER ECDSA P-256 / SHA-256 signature>", the key id
# naming Scripts/app-update-keys/<key id>.pub. The Windows updater (UpdateService.cs) pins the same
# keys and believes no checksum list without this signature.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
KEYS="${APP_UPDATE_KEYS_DIR:-$ROOT/Scripts/app-update-keys}"
MODE="${1:?usage: release-checksums-signature.sh sign|verify DIR}"
DIR="${2:?usage: release-checksums-signature.sh sign|verify DIR}"
LIST="$DIR/SHA256SUMS.txt"
SIG="$DIR/SHA256SUMS.txt.sig"
[ -f "$LIST" ] || { echo "no $LIST" >&2; exit 1; }
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT

public_pem() {
  local pub="$KEYS/$1.pub"
  [ -f "$pub" ] || { echo "unknown key $1: no $pub" >&2; exit 1; }
  # SubjectPublicKeyInfo header for an uncompressed P-256 point
  { printf '3059301306072a8648ce3d020106082a8648ce3d030107034200'; tr -d '\n' < "$pub"; } | xxd -r -p > "$T/pub.der"
  openssl pkey -pubin -inform DER -in "$T/pub.der" -out "$T/pub.pem"
}

verify() {
  local line key_id
  line="$(cat "$SIG")"
  [[ "$line" =~ ^([A-Za-z0-9._-]{1,32})\ ([A-Za-z0-9+/]{1,128}={0,2})$ ]] || { echo "malformed $SIG" >&2; exit 1; }
  key_id="${BASH_REMATCH[1]}"
  public_pem "$key_id"
  printf '%s' "${BASH_REMATCH[2]}" | openssl base64 -d -A > "$T/sig.der"
  openssl dgst -sha256 -verify "$T/pub.pem" -signature "$T/sig.der" "$LIST" >/dev/null \
    || { echo "$SIG does not verify with $key_id" >&2; exit 1; }
  echo "verified with $key_id"
}

case "$MODE" in
  sign)
    : "${APP_UPDATE_SIGNING_KEY:?APP_UPDATE_SIGNING_KEY is not set}"
    ( umask 077; printf '%s\n' "$APP_UPDATE_SIGNING_KEY" > "$T/key.pem" )
    # the key id is whichever pinned public key this private key matches
    point="$(openssl pkey -in "$T/key.pem" -pubout -outform DER | tail -c 65 | xxd -p | tr -d '\n')"
    openssl pkey -in "$T/key.pem" -pubout -outform DER | cmp -s -n 26 - <(printf '3059301306072a8648ce3d020106082a8648ce3d030107034200' | xxd -r -p) \
      || { echo "APP_UPDATE_SIGNING_KEY is not a P-256 key" >&2; exit 1; }
    key_id=""
    for pub in "$KEYS"/*.pub; do
      [ -f "$pub" ] && [ "$(tr -d '\n' < "$pub")" = "$point" ] && key_id="$(basename "$pub" .pub)"
    done
    [ -n "$key_id" ] || { echo "APP_UPDATE_SIGNING_KEY matches no key in $KEYS" >&2; exit 1; }
    openssl dgst -sha256 -sign "$T/key.pem" -out "$T/new.der" "$LIST"
    printf '%s %s\n' "$key_id" "$(openssl base64 -A < "$T/new.der")" > "$SIG"
    verify
    ;;
  verify) [ -f "$SIG" ] || { echo "no $SIG" >&2; exit 1; }; verify ;;
  *) echo "usage: release-checksums-signature.sh sign|verify DIR" >&2; exit 1 ;;
esac
