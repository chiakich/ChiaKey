#!/usr/bin/env bash
# Rollback drill for V2 lexicon updates: bad releases, a broken install and a
# package another process still uses, each followed by a real-engine check of
# what is installed. Runs LexiconPackageTool built with CHIAKEY_LEXICON_DRILL,
# which adds a throwaway signing key and serves the release URLs from a local
# directory; nothing touches the network or the user's Application Support.
#
# Usage: Scripts/drill-lexicon-v2-rollback.sh DATA_DIR
#   DATA_DIR holds a V2 lexicon.db and bigrams.ckb (e.g. a release's assets).
#   They are re-signed with a key made for this run, never a release key.
set -euo pipefail

DATA="$(cd "${1:?directory with lexicon.db and bigrams.ckb}" && pwd)"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SOURCE_DIR="$ROOT_DIR/ChiaKey-Source"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/chiakey-v2-drill.XXXXXX")"
trap 'kill $(jobs -p) 2>/dev/null || true; chmod -R u+w "$WORK" 2>/dev/null; rm -rf "$WORK"' EXIT

cmake -S "$SOURCE_DIR/Frameworks/ChiaKeyCore" -B "$WORK/build" \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
  -DCMAKE_CXX_FLAGS=-DCHIAKEY_LEXICON_DRILL >/dev/null
cmake --build "$WORK/build" --target chiakey_lexicon_package_tool -j 8 >/dev/null
TOOL="$WORK/build/chiakey_lexicon_package_tool"

KEY="$WORK/drill-key.pem"
openssl ecparam -name prime256v1 -genkey -noout -out "$KEY" 2>/dev/null
POINT="$(openssl ec -in "$KEY" -pubout -outform DER 2>/dev/null | tail -c 65 | xxd -p -c 200)"
OTHER_KEY="$WORK/other-key.pem"
openssl ecparam -name prime256v1 -genkey -noout -out "$OTHER_KEY" 2>/dev/null

ROOT="$WORK/LexiconV2"
SERVE="$WORK/serve"
CDN="$SERVE/cdn.chiaki.ch/chiakey/lexicon-v2/f2"
GH="$SERVE/github.com/chiakich/ChiaKey-Lexicon-V2/releases"
BUNDLE="$WORK/app/LexiconV2"
mkdir -p "$WORK/scratch" "$CDN" "$GH/latest/download"
COMMON=(--root "$ROOT" --resources "$SOURCE_DIR" --scratch "$WORK/scratch"
        --drill-trust "drill:$POINT")
UPDATE=(update "${COMMON[@]}" --drill-source "$SERVE" --min-interval 0)

failures=0
pass() { echo "PASS  $*"; }
fail() { echo "FAIL  $*"; failures=$((failures + 1)); }

current() { sed -n 's/.*"package": *"\([^"]*\)".*/\1/p' "$ROOT/f2/current.json" 2>/dev/null; }
# the installed package loads in the real engine and types its probes
engine_ok() { "$TOOL" status --root "$ROOT" --probe --resources "$SOURCE_DIR" --scratch "$WORK/scratch" >/dev/null 2>&1; }
no_leftovers() { [[ -z "$(ls -A "$ROOT/f2/staging" 2>/dev/null)" ]]; }

PROBES='[{"layout": "Standard", "keys": "su3cl3", "expect": "你好"},
    {"layout": "Standard", "keys": "ji3rm,62k7c96cl3", "expect": "我覺得還好"}]'
PUBLISHED="$(date -u -v-5d +%Y-%m-%dT%H:%M:%SZ)"

# manifest DIR VERSION [PROBES]: lists DIR's lexicon.db and bigrams.ckb
manifest() {
  local dir="$1" version="$2" probes="${3:-$PROBES}"
  entry() {
    printf '{"role": "%s", "name": "%s", "size": %s, "sha256": "%s"}' "$1" "$2" \
      "$(stat -f %z "$dir/$2")" "$(shasum -a 256 "$dir/$2" | cut -d' ' -f1)"
  }
  printf '{\n  "format": 2,\n  "version": "%s",\n  "published_at": "%s",\n  "key_id": "drill",\n  "files": [%s, %s],\n  "probes": %s\n}\n' \
    "$version" "$PUBLISHED" "$(entry lexicon-db lexicon.db)" \
    "$(entry bigram-store bigrams.ckb)" "$probes" > "$dir/manifest.json"
}
sign() { openssl dgst -sha256 -sign "${2:-$KEY}" "$1/manifest.json" | openssl base64 > "$1/manifest.json.sig"; }

# publish DIR VERSION [FILES_DIR]: both pointers name DIR's manifest; the data
# comes from FILES_DIR, which may differ from what the manifest lists
publish() {
  local dir="$1" version="$2" files="${3:-$1}"
  for name in manifest.json manifest.json.sig; do
    cp "$dir/$name" "$CDN/$name"
  done
  cp "$dir/manifest.json" "$GH/latest/download/manifest-f2.json"
  cp "$dir/manifest.json.sig" "$GH/latest/download/manifest-f2.json.sig"
  mkdir -p "$CDN/$version" "$GH/download/$version"
  for name in lexicon.db bigrams.ckb; do
    ln -f "$files/$name" "$CDN/$version/$name"
    ln -f "$files/$name" "$GH/download/$version/$name"
  done
}

release() {  # release NAME VERSION: a good package in $WORK/NAME
  mkdir -p "$WORK/$1"
  ln -f "$DATA/lexicon.db" "$DATA/bigrams.ckb" "$WORK/$1/" 2>/dev/null ||
    cp "$DATA/lexicon.db" "$DATA/bigrams.ckb" "$WORK/$1/"
  manifest "$WORK/$1" "$2"
  sign "$WORK/$1"
}

run_update() { "$TOOL" "${UPDATE[@]}" "$@" >"$WORK/last.log" 2>&1 || true; }

echo "== 1. first run, nothing published: the bundled package"
release bundle-src 2026.12.1
mkdir -p "$BUNDLE" && cp "$WORK/bundle-src"/* "$BUNDLE/"
run_update --bundled "$BUNDLE"
B1="$(current)"
[[ "$B1" == 2026.12.1-* ]] && engine_ok && grep -q "404" "$WORK/last.log" &&
  pass "bundled 2026.12.1 installed with both sources 404 ($B1)" ||
  fail "bundled install: $(cat "$WORK/last.log")"

echo "== 2. a good release replaces it"
release good 2026.12.2
publish "$WORK/good" 2026.12.2
run_update --bundled "$BUNDLE"
GOOD="$(current)"
[[ "$GOOD" == 2026.12.2-* ]] && engine_ok && [[ ! -d "$ROOT/f2/packages/$B1" ]] &&
  pass "2026.12.2 installed, bundled copy cleaned up" ||
  fail "good release: $(cat "$WORK/last.log")"

expect_kept() {  # expect_kept LABEL: still on GOOD, engine fine, no staging left
  # the round must have reached the bad release, not been skipped
  local why
  why="$(grep -m1 -E 'rejected|sha256|bytes|larger|probe' "$WORK/last.log" || true)"
  if [[ -n "$why" && "$(current)" == "$GOOD" ]] && engine_ok && no_leftovers; then
    pass "$1 -> kept $GOOD  [${why:0:110}]"
  else
    fail "$1 -> current $(current); $(cat "$WORK/last.log")"
  fi
}

echo "== 3. manifest signed by an unknown key"
release forged 2026.12.3
sign "$WORK/forged" "$OTHER_KEY"
publish "$WORK/forged" 2026.12.3
run_update
expect_kept "forged signature"

echo "== 4. signed manifest that names a bad file (hash mismatch)"
release badhash 2026.12.4
cp "$DATA/lexicon.db" "$WORK/tampered.db"
printf 'X' | dd of="$WORK/tampered.db" bs=1 seek=4096 conv=notrunc 2>/dev/null
mkdir -p "$WORK/badhash-files" && cp "$WORK/tampered.db" "$WORK/badhash-files/lexicon.db"
ln -f "$DATA/bigrams.ckb" "$WORK/badhash-files/bigrams.ckb"
publish "$WORK/badhash" 2026.12.4 "$WORK/badhash-files"
run_update
expect_kept "lexicon.db hash mismatch on both sources"

echo "== 5. partial download (file shorter than the manifest says)"
release short 2026.12.5
mkdir -p "$WORK/short-files"
head -c 1000000 "$DATA/lexicon.db" > "$WORK/short-files/lexicon.db"
ln -f "$DATA/bigrams.ckb" "$WORK/short-files/bigrams.ckb"
publish "$WORK/short" 2026.12.5 "$WORK/short-files"
run_update
expect_kept "truncated lexicon.db"

echo "== 6. signed, hashes match, but the package is not a valid V2 lexicon"
mkdir -p "$WORK/broken"
cp "$DATA/lexicon.db" "$WORK/broken/lexicon.db"
sqlite3 "$WORK/broken/lexicon.db" "DROP TABLE parameters;"
ln -f "$DATA/bigrams.ckb" "$WORK/broken/bigrams.ckb"
manifest "$WORK/broken" 2026.12.6 && sign "$WORK/broken"
publish "$WORK/broken" 2026.12.6
run_update
expect_kept "missing parameters table"

echo "== 7. valid package whose probe fails on the real engine"
release probefail 2026.12.7
manifest "$WORK/probefail" 2026.12.7 '[{"layout": "Standard", "keys": "su3cl3", "expect": "妳好"}]'
sign "$WORK/probefail"
publish "$WORK/probefail" 2026.12.7
run_update
expect_kept "probe mismatch"

echo "== 8. a killed update: staging left behind mid-download"
mkdir -p "$ROOT/f2/staging/crashed"
head -c 500000 "$DATA/lexicon.db" > "$ROOT/f2/staging/crashed/lexicon.db"
touch -t "$(date -v-2d +%Y%m%d%H%M)" "$ROOT/f2/staging/crashed" "$ROOT/f2/staging/crashed/lexicon.db"
publish "$WORK/good" 2026.12.2
run_update
if [[ "$(current)" == "$GOOD" ]] && engine_ok && no_leftovers; then
  pass "leftover staging from a killed run removed; kept $GOOD"
else
  fail "killed run: current $(current); $(ls -A "$ROOT/f2/staging")"
fi

echo "== 9. installed package damaged, same size; network down"
rm -rf "$SERVE" && mkdir -p "$SERVE"
pkg="$ROOT/f2/packages/$GOOD"
chmod u+w "$pkg/bigrams.ckb"  # installed files are read-only
printf 'X' | dd of="$pkg/bigrams.ckb" bs=1 seek=8192 conv=notrunc 2>/dev/null
run_update --bundled "$BUNDLE"
# the bundled package is older than the floor 2026.12.2, but beats a damaged one
if [[ "$(current)" == 2026.12.1-* ]] && engine_ok &&
   grep -q '"2026.12.2"' "$ROOT/f2/high-water.json"; then
  pass "damaged 2026.12.2 replaced by the bundled 2026.12.1; floor stays 2026.12.2"
else
  fail "damaged, offline: current $(current); $(cat "$WORK/last.log")"
fi

echo "== 10. network back: returns to 2026.12.2"
mkdir -p "$CDN" "$GH/latest/download"
publish "$WORK/good" 2026.12.2
run_update --bundled "$BUNDLE"
[[ "$(current)" == "$GOOD" ]] && engine_ok && pass "back on $GOOD" ||
  fail "recovery: current $(current); $(cat "$WORK/last.log")"

echo "== 11. package removed entirely, network down"
rm -rf "$SERVE" && mkdir -p "$SERVE"
chmod -R u+w "$ROOT/f2/packages"
rm -rf "$ROOT/f2/packages" "$ROOT/f2/current.json"
run_update --bundled "$BUNDLE"
[[ "$(current)" == 2026.12.1-* ]] && engine_ok && pass "bundled package reinstalled" ||
  fail "removed: current $(current); $(cat "$WORK/last.log")"

echo "== 12. an engine in another process keeps its package through an update"
"$TOOL" hold --root "$ROOT" --seconds 30 >"$WORK/hold.log" &
holder=$!
for _ in $(seq 50); do grep -q holding "$WORK/hold.log" && break; sleep 0.1; done
held="$(current)"
mkdir -p "$CDN" "$GH/latest/download"
publish "$WORK/good" 2026.12.2
run_update
if [[ "$(current)" == "$GOOD" && -f "$ROOT/f2/packages/$held/lexicon.db" ]]; then
  pass "switched to $GOOD; $held kept while held"
else
  fail "held package: current $(current); $(ls "$ROOT/f2/packages")"
fi
kill "$holder" 2>/dev/null || true; wait "$holder" 2>/dev/null || true
run_update
[[ ! -d "$ROOT/f2/packages/$held" ]] && pass "$held removed once released" ||
  fail "held package not cleaned after release"

echo "== 13. throttle: a second scheduled run sends nothing"
"$TOOL" update "${COMMON[@]}" --drill-source "$WORK/nowhere" --min-interval 72000 >"$WORK/last.log" 2>&1 || true
grep -q "checked less than" "$WORK/last.log" && pass "throttled within --min-interval" ||
  fail "throttle: $(cat "$WORK/last.log")"

echo "== 14. --due-only: says a check is due, sends nothing, does not wait"
before="$(current)"; code=0
"$TOOL" update "${COMMON[@]}" --drill-source "$WORK/nowhere" --min-interval 0 --max-delay 3600 --due-only >"$WORK/last.log" 2>&1 || code=$?
[[ "$code" -eq 5 && "$(current)" == "$before" ]] && pass "due-only exits 5" ||
  fail "due-only: exit $code; $(cat "$WORK/last.log")"
code=0
"$TOOL" update "${COMMON[@]}" --drill-source "$WORK/nowhere" --min-interval 72000 --due-only >"$WORK/last.log" 2>&1 || code=$?
[[ "$code" -eq 3 ]] && pass "due-only exits 3 within --min-interval" ||
  fail "due-only throttle: exit $code; $(cat "$WORK/last.log")"

echo
if [[ "$failures" -eq 0 ]]; then
  echo "Rollback drill passed."
else
  echo "Rollback drill: $failures failure(s)."
  exit 1
fi
