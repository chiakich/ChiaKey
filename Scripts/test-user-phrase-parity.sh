#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SOURCE_DIR="$ROOT_DIR/ChiaKey-Source"
TESTS_DIR="$SOURCE_DIR/Frameworks/Senshu/Tests"
CORE_SOURCE_DIR="$SOURCE_DIR/Frameworks/ChiaKeyCore/Source"
TMP_BASE="$(mktemp -d "${TMPDIR:-/tmp}/chiakey-user-phrase-parity.XXXXXX")"

trap 'rm -rf "$TMP_BASE"' EXIT

clang++ \
  -std=c++17 \
  -fno-objc-arc \
  -DOV_USE_SQLITE \
  -I"$SOURCE_DIR/Frameworks/HeaderShims" \
  -I"$SOURCE_DIR/Frameworks/OpenVanilla/Headers" \
  -I"$SOURCE_DIR/Frameworks/PlainVanilla/Headers" \
  -I"$SOURCE_DIR/Frameworks/Formosa/Headers" \
  -I"$SOURCE_DIR/Frameworks/Minotaur/Headers" \
  -I"$SOURCE_DIR/Frameworks/Senshu/Headers" \
  -I"$SOURCE_DIR/Frameworks/ChiaKeyCore/Headers" \
  -I"$SOURCE_DIR/Loaders/OSX-IMK" \
  -I"$SOURCE_DIR/Utilities/PhraseEditor/OSX" \
  "$TESTS_DIR/TestUserPhraseArchiveParity.mm" \
  "$SOURCE_DIR/Frameworks/Senshu/Source/BPMFUserPhraseHelper.cpp" \
  "$SOURCE_DIR/Utilities/PhraseEditor/OSX/PEUserPhraseStore.mm" \
  "$CORE_SOURCE_DIR/UserPhraseStore.cpp" \
  "$CORE_SOURCE_DIR/LexiconPackageManifest.cpp" \
  "$CORE_SOURCE_DIR/LexiconPackageSignature.cpp" \
  "$CORE_SOURCE_DIR/LexiconPackageStore.cpp" \
  "$SOURCE_DIR/Frameworks/Formosa/Source/Mandarin.cpp" \
  "$SOURCE_DIR/Frameworks/Minotaur/Source/Minotaur.cpp" \
  -framework Foundation \
  -framework AppKit \
  -framework Security \
  -lsqlite3 \
  -o "$TMP_BASE/TestUserPhraseArchiveParity"

mkdir -p "$TMP_BASE/home"
CFFIXED_USER_HOME="$TMP_BASE/home" \
  "$TMP_BASE/TestUserPhraseArchiveParity" "$TMP_BASE/home"

echo "User phrase parity tests passed."
