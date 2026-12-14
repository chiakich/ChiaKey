#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SOURCE_DIR="$ROOT_DIR/ChiaKey-Source"
HEADER_SHIMS="$SOURCE_DIR/Frameworks/HeaderShims"
MANJUSRI_DIR="$SOURCE_DIR/Frameworks/Manjusri"
TMP_BASE="$(mktemp -d "${TMPDIR:-/tmp}/chiakey-bigram-store.XXXXXX")"

trap 'rm -rf "$TMP_BASE"' EXIT

build() {
  local source="$1"
  local bin="$2"
  shift 2

  clang++ \
    -std=c++17 \
    -Wall \
    -DOV_USE_SQLITE \
    -I"$HEADER_SHIMS" \
    -I"$SOURCE_DIR/Frameworks/OpenVanilla/Headers" \
    -I"$SOURCE_DIR/Frameworks/PlainVanilla/Headers" \
    -I"$MANJUSRI_DIR/Headers" \
    "$source" \
    "$@" \
    -lsqlite3 \
    -o "$bin"
}

# Self-contained: builds its own store and SQLite fixtures, so no lexicon.
build "$MANJUSRI_DIR/Tests/TestBigramStore.cpp" "$TMP_BASE/TestBigramStore" \
  -fsanitize=address,undefined "$MANJUSRI_DIR/Source/Node.cpp"
"$TMP_BASE/TestBigramStore" "$TMP_BASE"

mkdir -p "$TMP_BASE/context"
build "$MANJUSRI_DIR/Tests/TestContextStores.cpp" "$TMP_BASE/TestContextStores" \
  -fsanitize=address,undefined "$MANJUSRI_DIR/Source/Node.cpp"
"$TMP_BASE/TestContextStores" "$TMP_BASE/context"

mkdir -p "$TMP_BASE/v2"
build "$MANJUSRI_DIR/Tests/TestLexiconV2.cpp" "$TMP_BASE/TestLexiconV2" \
  -fsanitize=address,undefined "$MANJUSRI_DIR/Source/Node.cpp"
"$TMP_BASE/TestLexiconV2" "$TMP_BASE/v2"

# With a lexicon at hand, also convert its bigrams table and read every row back.
LEXICON="${CHIAKEY_LOCAL_LEXICON_DB:-${HOME}/Library/Application Support/ChiaKey/Lexicons/active/ChiaKeySource.db}"
if [[ -f "$LEXICON" ]]; then
  build "$MANJUSRI_DIR/Tools/BigramStoreTool.cpp" "$TMP_BASE/BigramStoreTool" -O2
  "$TMP_BASE/BigramStoreTool" build --lexicon "$LEXICON" --out "$TMP_BASE/lexicon.ckb"
  "$TMP_BASE/BigramStoreTool" verify --lexicon "$LEXICON" --store "$TMP_BASE/lexicon.ckb"
else
  echo "No lexicon found; skipped the full-table round trip."
fi

echo "Bigram store tests passed."
