#!/bin/bash
# Turn a rescored experiment lexicon (bigrams still in SQLite) into a local
# "dev" V2 package: lexicon.db, bigrams.ckb and the manifest.json that
# Installer::installDev accepts.
#
# Usage: Scripts/make-dev-lexicon-v2.sh SOURCE_DB OUT_DIR [key=value ...]
#   key=value pairs go into the parameters table (e.g. user_phrase_prior=-4.5)
set -euo pipefail

SOURCE_DB="${1:?source lexicon}"
OUT_DIR="${2:?output directory}"
shift 2

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$ROOT/ChiaKey-Source"
for pair in "$@"; do
  [[ "$pair" =~ ^[a-z_]+=-?[0-9]+(\.[0-9]+)?$ ]] || { echo "bad parameter: $pair" >&2; exit 1; }
done
TOOL="$(mktemp -t bigram-store-tool)"
trap 'rm -f "$TOOL"' EXIT
clang++ -std=c++17 -O2 -DOV_USE_SQLITE \
  -I"$SRC/Frameworks/HeaderShims" -I"$SRC/Frameworks/OpenVanilla/Headers" \
  -I"$SRC/Frameworks/PlainVanilla/Headers" -I"$SRC/Frameworks/Manjusri/Headers" \
  "$SRC/Frameworks/Manjusri/Tools/BigramStoreTool.cpp" -lsqlite3 -o "$TOOL"

mkdir -p "$OUT_DIR"
PAIRING_ID="$(od -An -N16 -tx1 /dev/urandom | tr -d ' \n')"
"$TOOL" build --lexicon "$SOURCE_DB" --out "$OUT_DIR/bigrams.ckb" --pairing-id "$PAIRING_ID"

cp "$SOURCE_DB" "$OUT_DIR/lexicon.db"
{
  echo "DROP TABLE IF EXISTS bigrams;"
  echo "CREATE TABLE parameters (key TEXT PRIMARY KEY, value TEXT NOT NULL);"
  for pair in "$@"; do
    echo "INSERT INTO parameters VALUES('${pair%%=*}', '${pair#*=}');"
  done
  echo "DELETE FROM chiaki_db_metadata WHERE key IN ('schema_version', 'pairing_id', 'bigram_count');"
  echo "INSERT INTO chiaki_db_metadata VALUES('schema_version', '2');"
  echo "INSERT INTO chiaki_db_metadata VALUES('pairing_id', '$PAIRING_ID');"
  echo "VACUUM;"
} | sqlite3 "$OUT_DIR/lexicon.db"

"$TOOL" verify --lexicon "$SOURCE_DB" --store "$OUT_DIR/bigrams.ckb"

entry() {
  printf '    {"role": "%s", "name": "%s", "size": %s, "sha256": "%s"}' "$1" "$2" \
    "$(stat -f %z "$OUT_DIR/$2")" "$(shasum -a 256 "$OUT_DIR/$2" | cut -d' ' -f1)"
}
{
  printf '{\n  "format": 2,\n  "version": "dev",\n'
  printf '  "published_at": "%s",\n  "key_id": "dev",\n  "files": [\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)"
  entry lexicon-db lexicon.db; printf ',\n'
  entry bigram-store bigrams.ckb; printf '\n  ],\n'
  printf '  "probes": [\n    {"layout": "Standard", "keys": "su3cl3", "expect": "你好"}\n  ]\n}\n'
} > "$OUT_DIR/manifest.json"
ls -l "$OUT_DIR"
