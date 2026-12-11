#!/usr/bin/env bash
# Puts the V2 lexicon updater and the pinned V2 package into a built ChiaKey.app:
#   Contents/MacOS/LexiconPackageTool
#   Contents/Resources/LexiconV2/{manifest.json,manifest.json.sig,<data files>}
# The input method runs the tool hourly; the tool installs the bundled package
# whenever nothing installed is usable and checks the network once a day.
#
# Usage: Scripts/bundle-lexicon-v2.sh --app PATH [--from DIR]
#   --from DIR  use a package already on disk (still pinned by the env file)
# The package is fetched with gh, so a draft release works for its owner.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CORE_DIR="$ROOT_DIR/ChiaKey-Source/Frameworks/ChiaKeyCore"
source "$ROOT_DIR/Packaging/LexiconV2/bundled-package.env"

APP=""
FROM=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --app) APP="$2"; shift 2 ;;
    --from) FROM="$2"; shift 2 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
  esac
done
[[ -d "$APP/Contents" ]] || { echo "not an app bundle: $APP" >&2; exit 2; }

WORK="$(mktemp -d "${TMPDIR:-/tmp}/chiakey-lexicon-v2.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

VERSION="$(/usr/libexec/PlistBuddy -c "Print :CFBundleVersion" "$APP/Contents/Info.plist")"
echo "Building LexiconPackageTool ${VERSION} (x86_64 + arm64)"
cmake -S "$CORE_DIR" -B "$WORK/build" -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=OFF -DCMAKE_OSX_ARCHITECTURES="x86_64;arm64" \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=12.0 -DCHIAKEY_TOOL_VERSION="$VERSION" >/dev/null
cmake --build "$WORK/build" --target chiakey_lexicon_package_tool -j 8 >/dev/null
TOOL="$WORK/build/chiakey_lexicon_package_tool"

PACKAGE="$WORK/package"
mkdir -p "$PACKAGE"
if [[ -n "$FROM" ]]; then
  cp "$FROM/manifest.json" "$FROM/manifest.json.sig" "$PACKAGE/"
else
  echo "Fetching ${LEXICON_V2_REPO} ${LEXICON_V2_TAG}"
  gh release download "$LEXICON_V2_TAG" -R "$LEXICON_V2_REPO" \
    -p manifest.json -p manifest.json.sig -D "$PACKAGE"
fi
actual="$(shasum -a 256 "$PACKAGE/manifest.json" | cut -d' ' -f1)"
if [[ "$actual" != "$LEXICON_V2_MANIFEST_SHA256" ]]; then
  echo "manifest.json is not the pinned one: $actual" >&2
  exit 1
fi
# exactly the files the manifest lists; the installer refuses anything else
names="$(/usr/bin/plutil -extract files json -o - "$PACKAGE/manifest.json" |
  /usr/bin/ruby -rjson -e 'JSON.parse(STDIN.read).each { |f| n = f.fetch("name"); abort "bad name #{n}" unless n =~ /\A[A-Za-z0-9._-]+\z/; puts n }')"
for name in $names; do
  if [[ -n "$FROM" ]]; then
    cp "$FROM/$name" "$PACKAGE/"
  else
    gh release download "$LEXICON_V2_TAG" -R "$LEXICON_V2_REPO" -p "$name" -D "$PACKAGE"
  fi
done

# The same install the app will do, into an empty root: signature, hashes,
# structure and the manifest's probes on the real engine.
mkdir -p "$WORK/scratch"
"$TOOL" install-bundled --root "$WORK/root" --from "$PACKAGE" \
  --resources "$APP/Contents/Resources" --scratch "$WORK/scratch"
"$TOOL" status --root "$WORK/root" --probe \
  --resources "$APP/Contents/Resources" --scratch "$WORK/scratch"

rm -rf "$APP/Contents/Resources/LexiconV2"
mkdir -p "$APP/Contents/Resources/LexiconV2" "$APP/Contents/MacOS"
cp "$PACKAGE"/* "$APP/Contents/Resources/LexiconV2/"
cp "$TOOL" "$APP/Contents/MacOS/LexiconPackageTool"
echo "Bundled lexicon V2 ${LEXICON_V2_TAG} and LexiconPackageTool into $APP"
