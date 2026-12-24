#!/bin/bash
# Builds chiakey-commit and installs a V2 lexicon package for it (macOS, Linux).
#
#   Scripts/build-chiakey-commit.sh [--package DIR] [--out DIR]
#
# Needs CMake and a C++17 compiler; on Linux also the OpenSSL and libcurl
# headers (Debian/Ubuntu: libssl-dev libcurl4-openssl-dev). Without --package it downloads the latest signed release;
# --package installs a local dev build (manifest version "dev").
set -euo pipefail
repo="$(cd "$(dirname "$0")/.." && pwd)"
package=""
out="$repo/build/chiakey-commit"
while [ $# -gt 0 ]; do
  case "$1" in
    --package) package="${2:?--package needs a folder}"; shift 2 ;;
    --out) out="${2:?--out needs a folder}"; shift 2 ;;
    *) echo "usage: $0 [--package DIR] [--out DIR]" >&2; exit 2 ;;
  esac
done
build="$out/cmake"; root="$out/LexiconV2"; scratch="$out/scratch"
resources="$repo/ChiaKey-Source"

cmake -S "$resources/Frameworks/ChiaKeyCore" -B "$build" \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DCHIAKEY_ENGINE_TESTS=OFF
jobs="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"
cmake --build "$build" --target chiakey_commit chiakey_lexicon_package_tool -j "$jobs"

tool="$build/chiakey_lexicon_package_tool"
mkdir -p "$root" "$scratch"
status=0
if [ -n "$package" ]; then
  "$tool" install-dev --root "$root" --from "$package" \
    --resources "$resources" --scratch "$scratch" || status=$?
else
  "$tool" update --root "$root" --resources "$resources" \
    --scratch "$scratch" || status=$?
fi
# update: 3 means nothing newer is due, which is fine when one is installed
if [ "$status" -ne 0 ] && [ "$status" -ne 3 ]; then exit "$status"; fi
"$tool" status --root "$root"

echo
echo "Run (one row per stdin line, an empty folder for --writable):"
echo "  \"$build/chiakey-commit\" --resources \"$resources\" --package-root \"$root\" --writable <empty folder>"
