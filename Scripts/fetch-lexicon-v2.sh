#!/usr/bin/env bash
# Downloads the V2 lexicon package pinned in Packaging/LexiconV2/bundled-package.env.
# Usage: Scripts/fetch-lexicon-v2.sh DIR   (DIR must be new or empty; also runs in Git Bash)
# Fetched with gh, so a draft release works for its owner.
set -euo pipefail

[[ $# -eq 1 ]] || { echo "usage: $0 DIR" >&2; exit 2; }
DIR="$1"
source "$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)/Packaging/LexiconV2/bundled-package.env"

sha256() {
  if command -v sha256sum >/dev/null; then sha256sum <"$1"; else shasum -a 256 <"$1"; fi | cut -d' ' -f1
}
download() {
  gh release download "$LEXICON_V2_TAG" -R "$LEXICON_V2_REPO" -p "$1" -D "$DIR"
}

mkdir -p "$DIR"
[[ -z "$(ls -A "$DIR")" ]] || { echo "not empty: $DIR" >&2; exit 1; }
echo "Fetching ${LEXICON_V2_REPO} ${LEXICON_V2_TAG}"
download manifest.json
download manifest.json.sig
actual="$(sha256 "$DIR/manifest.json")"
if [[ "$actual" != "$LEXICON_V2_MANIFEST_SHA256" ]]; then
  echo "manifest.json is not the pinned one: $actual" >&2
  exit 1
fi

# "name" and "sha256" of each entry of files, in the order the manifest writes them
entries="$(tr -d '\n' <"$DIR/manifest.json" | sed 's/.*"files" *: *\[\([^]]*\)\].*/\1/' | tr '}' '\n')"
files="$(sed -n 's/.*"name" *: *"\([A-Za-z0-9._-]*\)".*"sha256" *: *"\([0-9a-f]\{64\}\)".*/\1 \2/p' <<<"$entries")"
if [[ -z "$files" || "$(grep -c . <<<"$files")" -ne "$(grep -c '"sha256"' <<<"$entries")" ]]; then
  echo "cannot read the file list in manifest.json" >&2
  exit 1
fi
while read -r name expected; do
  download "$name" </dev/null
  if [[ "$(sha256 "$DIR/$name")" != "$expected" ]]; then
    echo "$name does not match the manifest" >&2
    exit 1
  fi
done <<<"$files"
echo "Lexicon V2 ${LEXICON_V2_TAG} is in $DIR"
