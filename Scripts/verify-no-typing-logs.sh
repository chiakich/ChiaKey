#!/usr/bin/env bash
# Fail when a release build carries the dev-only typing logs, which record what
# is typed and must exist only in dev-install builds (CHIAKEY_DEV_LOGGING).
#
# Usage: verify-no-typing-logs.sh <pkg | directory | file>...
set -euo pipefail

[[ $# -gt 0 ]] || { echo "usage: $0 <pkg | directory | file>..." >&2; exit 2; }

# Strings only the logging code compiles in: its file names and its tables.
markers=(TypingSentenceLog TypingRepairLog typing_repair_stats "INSERT INTO sentences")
pattern="$(IFS='|'; echo "${markers[*]}")"

work="$(mktemp -d "${TMPDIR:-/tmp}/verify-no-typing-logs.XXXXXX")"
trap 'rm -rf "$work"' EXIT

found=0
index=0
for target in "$@"; do
  index=$((index + 1))
  scan="$target"
  if [[ "$target" == *.pkg ]]; then
    # a bundle-style package keeps its payload compressed, where grep sees nothing
    [[ -f "$target" ]] || { echo "verify-no-typing-logs: not a flat package: $target" >&2; exit 2; }
    scan="$work/$index/$(basename "$target" .pkg)"
    mkdir -p "$work/$index"
    pkgutil --expand-full "$target" "$scan" >/dev/null
  fi
  [[ -e "$scan" ]] || { echo "verify-no-typing-logs: no such path: $target" >&2; exit 2; }
  # grep exits 1 for no match and 2 for a file it could not read: only 1 passes
  rc=0
  hits="$(grep -rlaE "$pattern" "$scan")" || rc=$?
  if [[ "$rc" -gt 1 ]]; then
    echo "verify-no-typing-logs: could not read everything in $target" >&2
    exit 2
  fi
  if [[ -n "$hits" ]]; then
    found=1
    echo "verify-no-typing-logs: typing log code found in $target:" >&2
    sed "s|^$work/[0-9]*/||" <<<"$hits" >&2
  fi
done

if [[ "$found" -ne 0 ]]; then
  exit 1
fi
echo "verify-no-typing-logs: no typing log code in $*"
