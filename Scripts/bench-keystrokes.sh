#!/usr/bin/env bash
# Build KeystrokeBench (optimised) and run it; arguments are passed through.
# See ChiaKey-Source/Frameworks/ChiaKeyCore/Tools/KeystrokeBench.cpp.
#
# Example:
#   Scripts/bench-keystrokes.sh --lexicon DB --writable "$(mktemp -d)" \
#     --keys ChiaKey-Source/Frameworks/ChiaKeyCore/Tests/bench-keys.tsv
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SOURCE_DIR="$ROOT_DIR/ChiaKey-Source"
TMP_BASE="$(mktemp -d "${TMPDIR:-/tmp}/chiakey-bench.XXXXXX")"
trap 'rm -rf "$TMP_BASE"' EXIT

source "$ROOT_DIR/Scripts/core-build-settings.sh"

clang++ \
  -std=c++17 -O2 \
  "${CORE_DEFINES[@]}" \
  "${CORE_INCLUDES[@]}" \
  "$SOURCE_DIR/Frameworks/ChiaKeyCore/Tools/KeystrokeBench.cpp" \
  "${CORE_SOURCES[@]}" \
  "${CORE_LIBRARIES[@]}" \
  -o "$TMP_BASE/bench"

"$TMP_BASE/bench" --resources "$SOURCE_DIR" "$@"
