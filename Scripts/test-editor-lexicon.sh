#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SOURCE_DIR="$ROOT_DIR/ChiaKey-Source"
CORE_DIR="$SOURCE_DIR/Frameworks/ChiaKeyCore"
EDITOR_DIR="$SOURCE_DIR/Utilities/PhraseEditor/OSX"
TMP_BASE="$(mktemp -d "${TMPDIR:-/tmp}/chiakey-editor-lexicon.XXXXXX")"

trap 'rm -rf "$TMP_BASE"' EXIT

# Self-contained: both tests install their own small package, so no lexicon.
COMMON=(
  -std=c++17
  -I"$SOURCE_DIR/Frameworks/HeaderShims"
  -I"$CORE_DIR/Source"
  -I"$CORE_DIR/Tests"
  -I"$SOURCE_DIR/Frameworks/Manjusri/Headers"
)
PACKAGE_SOURCES=(
  "$CORE_DIR/Source/LexiconPackageManifest.cpp"
  "$CORE_DIR/Source/LexiconPackageSignature.cpp"
  "$CORE_DIR/Source/LexiconPackageStore.cpp"
)

# The shared resolver on its own.
clang++ "${COMMON[@]}" \
  -fsanitize=address,undefined \
  -fno-sanitize-recover=undefined \
  "$CORE_DIR/Tests/EditorLexiconTests.cpp" \
  "${PACKAGE_SOURCES[@]}" \
  -lsqlite3 \
  -framework Security -framework CoreFoundation \
  -o "$TMP_BASE/EditorLexiconTests"
"$TMP_BASE/EditorLexiconTests" "$TMP_BASE"

# The store behind the Phrase Editor and Preferences. CFFIXED_USER_HOME keeps
# it off the real profile; the test refuses to run if that did not take effect.
clang++ "${COMMON[@]}" \
  -ObjC++ \
  -fno-objc-arc \
  -I"$EDITOR_DIR" \
  -I"$SOURCE_DIR/Loaders/OSX-IMK" \
  -I"$SOURCE_DIR/Frameworks/Formosa/Headers" \
  "$SOURCE_DIR/Utilities/PhraseEditor/Tests/TestPhraseEditorLexicon.mm" \
  "$EDITOR_DIR/PEUserPhraseStore.mm" \
  "$SOURCE_DIR/Frameworks/Formosa/Source/Mandarin.cpp" \
  "${PACKAGE_SOURCES[@]}" \
  -framework Foundation -framework AppKit -framework Security \
  -lsqlite3 \
  -o "$TMP_BASE/TestPhraseEditorLexicon"
mkdir -p "$TMP_BASE/home"
CFFIXED_USER_HOME="$TMP_BASE/home" "$TMP_BASE/TestPhraseEditorLexicon" "$TMP_BASE/home"

echo "Editor lexicon tests passed."
