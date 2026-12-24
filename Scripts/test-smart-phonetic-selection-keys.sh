#!/usr/bin/env bash
set -euo pipefail
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TEST_DIR="$(mktemp -d "${TMPDIR:-/tmp}/chiakey-selection-keys.XXXXXX")"
trap 'rm -rf "$TEST_DIR"' EXIT
SOURCE_DIR="$ROOT_DIR/ChiaKey-Source"
PREFERENCES_DIR="$SOURCE_DIR/PreferenceApplications/OSX"
clang -fno-objc-arc -I"$PREFERENCES_DIR" -I"$SOURCE_DIR/Frameworks/LFExtensions" \
  -I"$SOURCE_DIR/Loaders/OSX-IMK" -include "$SOURCE_DIR/Frameworks/LFExtensions/LFUtilities.h" \
  "$ROOT_DIR/Scripts/tests/TestSmartPhoneticSelectionKeys.m" \
  "$PREFERENCES_DIR/TakaoSmartPhonetic.m" \
  -framework Cocoa -o "$TEST_DIR/test-selection-keys"
"$TEST_DIR/test-selection-keys" "$TEST_DIR"
