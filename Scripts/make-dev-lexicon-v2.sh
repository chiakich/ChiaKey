#!/bin/bash
# Turn a rescored experiment lexicon (bigrams still in SQLite) into a local
# "dev" V2 package: lexicon.db, bigrams.ckb and the manifest.json that
# Installer::installDev accepts.
#
# Usage: Scripts/make-dev-lexicon-v2.sh SOURCE_DB OUT_DIR [key=value ...]
#   key=value pairs go into the parameters table (e.g. user_phrase_prior=-4.5)
# With CHARS_TSV and TRIGRAMS_TSV set (the lexicon builder's char-pair and
# trigram tables), it makes a format 3 package with chars.ckc and trigrams.ckt;
# pass their weights as parameters (char_pair_weight=0.15 trigram_weight=0.75).
set -euo pipefail

SOURCE_DB="${1:?source lexicon}"
OUT_DIR="${2:?output directory}"
shift 2

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$ROOT/ChiaKey-Source"
for pair in "$@"; do
  [[ "$pair" =~ ^[a-z_]+=-?[0-9]+(\.[0-9]+)?$ ]] || { echo "bad parameter: $pair" >&2; exit 1; }
done
FORMAT=2
if [[ -n "${CHARS_TSV:-}" || -n "${TRIGRAMS_TSV:-}" ]]; then
  [[ -f "${CHARS_TSV:-}" && -f "${TRIGRAMS_TSV:-}" ]] || { echo "set both CHARS_TSV and TRIGRAMS_TSV" >&2; exit 1; }
  FORMAT=3
fi
TOOL="$(mktemp -t bigram-store-tool)"
CONTEXT_TOOL="$(mktemp -t context-store-tool)"
trap 'rm -f "$TOOL" "$CONTEXT_TOOL"' EXIT
clang++ -std=c++17 -O2 -DOV_USE_SQLITE \
  -I"$SRC/Frameworks/HeaderShims" -I"$SRC/Frameworks/OpenVanilla/Headers" \
  -I"$SRC/Frameworks/PlainVanilla/Headers" -I"$SRC/Frameworks/Manjusri/Headers" \
  "$SRC/Frameworks/Manjusri/Tools/BigramStoreTool.cpp" -lsqlite3 -o "$TOOL"
if [[ "$FORMAT" == 3 ]]; then
  clang++ -std=c++17 -O2 -I"$SRC/Frameworks/Manjusri/Headers" \
    "$SRC/Frameworks/Manjusri/Tools/ContextStoreTool.cpp" -o "$CONTEXT_TOOL"
fi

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
if [[ "$FORMAT" == 3 ]]; then
  "$CONTEXT_TOOL" chars --in "$CHARS_TSV" --out "$OUT_DIR/chars.ckc" --pairing-id "$PAIRING_ID"
  "$CONTEXT_TOOL" trigrams --in "$TRIGRAMS_TSV" --out "$OUT_DIR/trigrams.ckt" --pairing-id "$PAIRING_ID"
else
  # left by an earlier format 3 build into the same OUT_DIR; install would refuse them
  rm -f "$OUT_DIR/chars.ckc" "$OUT_DIR/trigrams.ckt"
fi

entry() {
  printf '    {"role": "%s", "name": "%s", "size": %s, "sha256": "%s"}' "$1" "$2" \
    "$(stat -f %z "$OUT_DIR/$2")" "$(shasum -a 256 "$OUT_DIR/$2" | cut -d' ' -f1)"
}
{
  printf '{\n  "format": %s,\n  "version": "dev",\n' "$FORMAT"
  printf '  "published_at": "%s",\n  "key_id": "dev",\n  "files": [\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)"
  entry lexicon-db lexicon.db; printf ',\n'
  entry bigram-store bigrams.ckb
  if [[ "$FORMAT" == 3 ]]; then
    printf ',\n'; entry char-pair-store chars.ckc
    printf ',\n'; entry trigram-store trigrams.ckt
  fi
  printf '\n  ],\n'
  printf '  "probes": [\n    {"layout": "Standard", "keys": "su3cl3", "expect": "你好"}\n  ]\n}\n'
} > "$OUT_DIR/manifest.json"
ls -l "$OUT_DIR"
