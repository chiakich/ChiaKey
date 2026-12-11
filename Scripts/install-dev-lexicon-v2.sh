#!/usr/bin/env bash
# Install a dev V2 package (from Scripts/make-dev-lexicon-v2.sh) the way the
# input method would install a downloaded one: same checks, real-engine probes.
#
# Usage: Scripts/install-dev-lexicon-v2.sh PACKAGE_DIR LEXICON_V2_ROOT
#
# The root every ChiaKey on this Mac reads, dev and release alike, is
#   ~/Library/Application Support/ChiaKey/LexiconV2
# A build that understands V2 uses the package from its next lexicon reload,
# and an update never replaces a dev package. To go back to the V1 lexicon,
# move that directory away and reload the input method.
set -euo pipefail

PACKAGE_DIR="${1:?package directory}"
LEXICON_ROOT="${2:?lexicon V2 root (see the header of this script)}"

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SOURCE_DIR="$ROOT_DIR/ChiaKey-Source"
TMP_BASE="$(mktemp -d "${TMPDIR:-/tmp}/chiakey-install-dev.XXXXXX")"
trap 'rm -rf "$TMP_BASE"' EXIT

source "$ROOT_DIR/Scripts/core-build-settings.sh"

clang++ \
  -std=c++17 -O1 \
  "${CORE_DEFINES[@]}" \
  "${CORE_INCLUDES[@]}" \
  "$SOURCE_DIR/Frameworks/ChiaKeyCore/Tools/LexiconPackageTool.cpp" \
  "$SOURCE_DIR/Frameworks/ChiaKeyCore/Source/LexiconDownload.cpp" \
  "$SOURCE_DIR/Frameworks/ChiaKeyCore/Source/LexiconHttpFetcher.cpp" \
  "${CORE_SOURCES[@]}" \
  "${CORE_LIBRARIES[@]}" -lcurl -framework CFNetwork \
  -o "$TMP_BASE/tool"

mkdir -p "$TMP_BASE/scratch" "$LEXICON_ROOT"
"$TMP_BASE/tool" install-dev --root "$LEXICON_ROOT" --from "$PACKAGE_DIR" \
  --resources "$SOURCE_DIR" --scratch "$TMP_BASE/scratch"
"$TMP_BASE/tool" status --root "$LEXICON_ROOT"
