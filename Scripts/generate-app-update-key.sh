#!/usr/bin/env bash
# usage: Scripts/generate-app-update-key.sh KEY_ID PRIVATE_KEY_FILE
# Creates a P-256 key for signing release checksums. Only the public half enters the repository
# (Scripts/app-update-keys/KEY_ID.pub); keep PRIVATE_KEY_FILE outside it.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
KEY_ID="${1:?usage: generate-app-update-key.sh KEY_ID PRIVATE_KEY_FILE}"
OUT="${2:?usage: generate-app-update-key.sh KEY_ID PRIVATE_KEY_FILE}"
[[ "$KEY_ID" =~ ^[A-Za-z0-9._-]{1,32}$ ]] || { echo "key id: letters, digits, . _ - only" >&2; exit 1; }
PUB="$ROOT/Scripts/app-update-keys/$KEY_ID.pub"
[ ! -e "$PUB" ] || { echo "$PUB already exists" >&2; exit 1; }
[ ! -e "$OUT" ] || { echo "$OUT already exists" >&2; exit 1; }
mkdir -p "$(dirname "$OUT")"
case "$(cd "$(dirname "$OUT")" && pwd -P)/" in
  "$(cd "$ROOT" && pwd -P)/"*) echo "keep the private key outside the repository" >&2; exit 1 ;;
esac
( umask 077; openssl ecparam -name prime256v1 -genkey -noout -out "$OUT" )
openssl pkey -in "$OUT" -pubout -outform DER | tail -c 65 | xxd -p | tr -d '\n' > "$PUB"
echo >> "$PUB"
echo "private key: $OUT (keep it out of the repository)"
echo "public key:  $PUB"
echo "pin it in ReleaseSigningKeys (UpdateService.cs): { \"$KEY_ID\", \"$(tr -d '\n' < "$PUB")\" },"
