#!/usr/bin/env bash
# Uploads build/iboot.iso to dev.zandex.org as an alpha image:
#   ZANDEX_TOKEN   a token from dev.zandex.org/#/tokens that may send images
#                  (trusted, so it is published without waiting for review)
#   VERSION        e.g. 0.1.0-alpha.42 (letters, digits and . + _ -)
#   NOTES          optional, one line
# pkg.zandex.org keeps the newest 20 alpha images.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
# fixed: the token is only ever sent to dev.zandex.org
API=https://dev.zandex.org
: "${ZANDEX_TOKEN:?set ZANDEX_TOKEN (a dev.zandex.org token that may send images)}"
: "${VERSION:?set VERSION}"
iso="$ROOT/build/iboot.iso"
[ -s "$iso" ] || { echo "no $iso: build first" >&2; exit 2; }

name="zandex-$VERSION-x86_64.iso"
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
ln -s "$iso" "$tmp/$name"
echo "uploading $name ($(du -h "$iso" | cut -f1)) to $API as alpha"
# the token goes in a header file, so it is never on a command line
printf 'Authorization: Bearer %s\n' "$ZANDEX_TOKEN" > "$tmp/auth"
code=$(curl -sS -o "$tmp/out" -w '%{http_code}' --retry 2 --proto '=https' --tlsv1.2 --max-redirs 0 \
  -H @"$tmp/auth" \
  --form-string "version=$VERSION" --form-string channel=alpha --form-string "notes=${NOTES:-}" \
  -F "file=@$tmp/$name;type=application/octet-stream" \
  "$API/api/v1/os/releases")
cat "$tmp/out"; echo
case "$code" in
  201) grep -q '"published":true' "$tmp/out" && echo "published: https://pkg.zandex.org/releases/" \
         || echo "uploaded; it waits for review (the token is not a trusted source)" ;;
  *) echo "upload failed: HTTP $code" >&2; exit 1 ;;
esac
