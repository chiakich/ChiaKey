#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SOURCE_DIR="$ROOT_DIR/ChiaKey-Source"
CORE_DIR="$SOURCE_DIR/Frameworks/ChiaKeyCore"
TMP_BASE="$(mktemp -d "${TMPDIR:-/tmp}/chiakey-lexicon-package.XXXXXX")"
TEST_BIN="$TMP_BASE/LexiconPackageTests"

trap 'rm -rf "$TMP_BASE"' EXIT

# Self-contained: builds its own packages, so no lexicon and no network.
clang++ \
  -std=c++17 \
  -Wall -Wextra \
  -fsanitize=address,undefined \
  -fno-sanitize-recover=undefined \
  -I"$CORE_DIR/Headers" \
  -I"$CORE_DIR/Source" \
  -I"$SOURCE_DIR/Frameworks/Manjusri/Headers" \
  "$CORE_DIR/Tests/LexiconPackageTests.cpp" \
  "$CORE_DIR/Source/LexiconPackageManifest.cpp" \
  "$CORE_DIR/Source/LexiconPackageSignature.cpp" \
  "$CORE_DIR/Source/LexiconPackageStore.cpp" \
  "$CORE_DIR/Source/LexiconDownload.cpp" \
  -lsqlite3 \
  -framework Security -framework CoreFoundation \
  -o "$TEST_BIN"

"$TEST_BIN" "$TMP_BASE"

# The release pipeline signs with OpenSSL, so check a signature made that way
# from scratch rather than only the one vector compiled into the test.
if command -v openssl >/dev/null 2>&1; then
  KEY="$TMP_BASE/signing-key.pem"
  MANIFEST="$TMP_BASE/signed-manifest.json"
  openssl ecparam -name prime256v1 -genkey -noout -out "$KEY" 2>/dev/null
  POINT="$(openssl ec -in "$KEY" -pubout -outform DER 2>/dev/null | tail -c 65 | xxd -p -c 200)"
  printf '{"format": 2, "version": "2027.01.3"}\n' > "$MANIFEST"
  openssl dgst -sha256 -sign "$KEY" "$MANIFEST" | openssl base64 > "$MANIFEST.sig"

  "$TEST_BIN" --verify "$POINT" "$MANIFEST" "$MANIFEST.sig" >/dev/null

  printf ' ' >> "$MANIFEST"
  if "$TEST_BIN" --verify "$POINT" "$MANIFEST" "$MANIFEST.sig" >/dev/null; then
    echo "A modified manifest passed its signature check." >&2
    exit 1
  fi
  # tools/sign_manifest.sh in ChiaKey-Lexicon-V2 writes one line, no newline
  printf '{"format": 2, "version": "2027.01.3"}\n' > "$MANIFEST"
  openssl dgst -sha256 -sign "$KEY" "$MANIFEST" | openssl base64 -A > "$MANIFEST.sig"
  "$TEST_BIN" --verify "$POINT" "$MANIFEST" "$MANIFEST.sig" >/dev/null
  echo "OpenSSL-signed manifest verified; modified copy rejected."
else
  echo "No openssl found; skipped the freshly signed manifest check."
fi

echo "Lexicon package tests passed."
