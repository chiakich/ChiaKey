#!/usr/bin/env bash
# Deletes old installers from R2. GitHub keeps every release; notes and checksums stay.
set -euo pipefail
: "${R2_S3_ENDPOINT:?}" "${R2_BUCKET:?}" "${R2_ACCESS_KEY_ID:?}" "${R2_SECRET_ACCESS_KEY:?}"
: "${TAG:?}"
# Per channel, so a client on a feed cached before this release still finds its package.
KEEP="${KEEP:-2}"
[[ "$KEEP" =~ ^[1-9][0-9]?$ ]] || { echo "KEEP must be 1 to 99" >&2; exit 1; }
r2() {
  local method="$1" path="$2"
  curl --fail --silent --show-error --aws-sigv4 "aws:amz:auto:s3" \
    --user "${R2_ACCESS_KEY_ID}:${R2_SECRET_ACCESS_KEY}" \
    -X "$method" "${R2_S3_ENDPOINT}/${R2_BUCKET}${path}"
}
# Everything is read before the first deletion, so a failed read deletes nothing.
keep="$TAG"
for feed in appcast.json updates/macos/appcast.json updates/windows/appcast.json; do
  body="$(r2 GET "/chiakey/$feed")"
  tags="$(jq -er '[.stable.tag, .beta.tag] | map(select(. != null)) | if length > 0 then .[] else error("no tags") end' <<<"$body")"
  keep="$keep"$'\n'"$tags"
done
keys=""
for prefix in chiakey/releases/ chiakey/updates/windows/releases/; do
  listing="$(r2 GET "?list-type=2&prefix=$prefix")"
  # A partial listing could hide the newest versions.
  [[ "$listing" == *"<IsTruncated>false</IsTruncated>"* ]] || { echo "Incomplete listing of $prefix" >&2; exit 1; }
  keys="$keys"$'\n'"$(tr '<' '\n' <<<"$listing" | sed -n 's|^Key>||p')"
done
# Only "no match" may pass; any other grep error must stop before a deletion.
match() { grep "$@" || [[ $? -eq 1 ]]; }
packages="$(match -E '/releases/v[0-9]+\.[0-9]+\.[0-9]+(-beta\.[0-9]+)?/[^/]+\.(pkg|exe)$' <<<"$keys")"
tags="$(sed -E 's|.*/releases/([^/]+)/.*|\1|' <<<"$packages" | sort -uV)"
keep="$keep"$'\n'"$(match -v -- '-beta\.' <<<"$tags" | tail -n "$KEEP")"
keep="$keep"$'\n'"$(match -- '-beta\.' <<<"$tags" | tail -n "$KEEP")"
while IFS= read -r key; do
  [[ -n "$key" ]] || continue
  tag="$(sed -E 's|.*/releases/([^/]+)/.*|\1|' <<<"$key")"
  case $'\n'"$keep"$'\n' in *$'\n'"$tag"$'\n'*) continue ;; esac
  r2 DELETE "/$key"
  echo "Deleted $key"
done <<<"$packages"
