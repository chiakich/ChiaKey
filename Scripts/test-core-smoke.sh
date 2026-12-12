#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SOURCE_DIR="$ROOT_DIR/ChiaKey-Source"
ACTIVE_DB="${HOME}/Library/Application Support/ChiaKey/Lexicons/active/ChiaKeySource.db"
BUNDLED_DB="$SOURCE_DIR/Distributions/Takao/CookedDatabase/ChiaKeySource.db"
# A sibling of Lexicons, never inside it, so a download here cannot disturb the
# lexicon an installed ChiaKey is using.
CACHE_ROOT="${HOME}/Library/Application Support/ChiaKey/Lexicons-smoke-cache"
CACHED_DB="$CACHE_ROOT/active/ChiaKeySource.db"
TMP_BASE="$(mktemp -d "${TMPDIR:-/tmp}/chiakey-core-smoke.XXXXXX")"
TMP_WRITABLE="$TMP_BASE/writable"
SMOKE_BIN="$TMP_BASE/chiakey-core-smoke"

trap 'rm -rf "$TMP_BASE"' EXIT

mkdir -p "$TMP_WRITABLE"

LEXICON_DB="${CHIAKEY_LOCAL_LEXICON_DB:-}"
for candidate in "$ACTIVE_DB" "$BUNDLED_DB" "$CACHED_DB"; do
  [[ -n "$LEXICON_DB" ]] && break
  [[ -f "$candidate" ]] && LEXICON_DB="$candidate"
done

# Nothing local: fetch a release into the cache. install-lexicon-release.sh owns
# the verification rules, including the cross-origin SHA256SUMS check, so this
# must not grow its own download path.
if [[ -z "$LEXICON_DB" ]]; then
  if [[ "${CHIAKEY_SMOKE_NO_DOWNLOAD:-0}" == "1" ]]; then
    echo "No ChiaKeySource.db found and downloads are disabled." >&2
    echo "Looked at: $ACTIVE_DB, $BUNDLED_DB, $CACHED_DB" >&2
    exit 1
  fi
  echo "No ChiaKeySource.db found; downloading a release (about 50 MB) into:"
  echo "  $CACHE_ROOT"
  echo "Set CHIAKEY_SMOKE_NO_DOWNLOAD=1 to fail instead."
  "$ROOT_DIR/Scripts/install-lexicon-release.sh" --install-root "$CACHE_ROOT"
  LEXICON_DB="$CACHED_DB"
fi

if [[ ! -f "$LEXICON_DB" ]]; then
  echo "ChiaKeySource.db not found: $LEXICON_DB" >&2
  exit 1
fi
echo "Lexicon: $LEXICON_DB"

source "$ROOT_DIR/Scripts/core-build-settings.sh"

clang++ \
  -std=c++17 \
  "${CORE_DEFINES[@]}" \
  "${CORE_INCLUDES[@]}" \
  -I"$SOURCE_DIR/Frameworks/ChiaKeyCore/Source" \
  "$SOURCE_DIR/Frameworks/ChiaKeyCore/Tests/ChiaKeyCoreSmoke.cpp" \
  "${CORE_SOURCES[@]}" \
  "${CORE_LIBRARIES[@]}" \
  -o "$SMOKE_BIN"

# The same lexicon in V2 form, so the package loading path is exercised too.
"$ROOT_DIR/Scripts/make-dev-lexicon-v2.sh" "$LEXICON_DB" "$TMP_BASE/package" >/dev/null

"$SMOKE_BIN" "$ROOT_DIR" "$TMP_WRITABLE" "$LEXICON_DB" "$TMP_BASE/package"
