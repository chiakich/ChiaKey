#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SOURCE_DIR="$ROOT_DIR/ChiaKey-Source"

if [[ -z "${DEVELOPER_DIR:-}" && -d "/Applications/Xcode.app/Contents/Developer" ]]; then
  export DEVELOPER_DIR="/Applications/Xcode.app/Contents/Developer"
fi

SDK_PATH="$(xcrun --sdk iphoneos --show-sdk-path)"

xcrun --sdk iphoneos clang \
  -x c \
  -fsyntax-only \
  -target arm64-apple-ios17.0 \
  -isysroot "$SDK_PATH" \
  -I"$SOURCE_DIR/Frameworks/ChiaKeyCore/Headers" \
  -include "$SOURCE_DIR/Frameworks/ChiaKeyCore/Headers/ChiaKeyCore/ChiaKeyCoreC.h" \
  /dev/null

source "$ROOT_DIR/Scripts/core-build-settings.sh"

xcrun --sdk iphoneos clang++ \
  -std=c++17 \
  -fsyntax-only \
  -target arm64-apple-ios17.0 \
  -isysroot "$SDK_PATH" \
  "${CORE_DEFINES[@]}" \
  "${CORE_INCLUDES[@]}" \
  "${CORE_SOURCES[@]}"
