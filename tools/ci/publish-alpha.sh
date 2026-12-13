#!/usr/bin/env bash
# Uploads build/iboot.iso to dev.zandex.org as an alpha image:
#   ZANDEX_TOKEN   a token from dev.zandex.org/#/tokens that may send images
#                  (trusted, so it is published without waiting for review)
#   VERSION        e.g. 0.1.0-alpha.42 (letters, digits and . + _ -)
#   NOTES          optional, one line
# pkg.zandex.org keeps the newest 20 alpha images.
# With build/release (tools/update/make-release.sh) it is a system update too:
# the manifest, and the objects the server lacks with the patches, as a tar.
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
# the token goes in a header file, so it is never on a command line
printf 'Authorization: Bearer %s\n' "$ZANDEX_TOKEN" > "$tmp/auth"
update=()
rel="$ROOT/build/release"
if [ -s "$rel/manifest" ]; then
  # which objects the server lacks (the rest it has from earlier releases)
  # each hash once: files with the same contents share one object
  python3 -c 'import json,sys; print(json.dumps({"hashes": sorted({l.split()[1] for l in open(sys.argv[1]) if l.startswith("f ")})}))' \
    "$rel/manifest" > "$tmp/hashes.json"
  code=$(curl -sS -o "$tmp/missing.json" -w '%{http_code}' --retry 2 --proto '=https' --tlsv1.2 --max-redirs 0 \
    -H @"$tmp/auth" -H 'Content-Type: application/json' --data-binary @"$tmp/hashes.json" "$API/api/v1/os/objects/missing")
  if [ "$code" = 404 ]; then
    # a server without system updates yet: the ISO alone
    echo "::warning::dev.zandex.org takes no system updates yet: the ISO alone"
    rel=""
  elif [ "$code" != 200 ]; then
    echo "objects/missing: HTTP $code $(head -c 300 "$tmp/missing.json")" >&2; exit 1
  fi
fi
if [ -n "$rel" ] && [ -s "$rel/manifest" ]; then
  mkdir -p "$tmp/up/objects" "$tmp/up/patches"
  python3 -c 'import json,sys; print("\n".join(sorted(set(json.load(open(sys.argv[1]))["missing"]))))' "$tmp/missing.json" |
    while read -r h; do [ -n "$h" ] && ln -s "$rel/objects/$h" "$tmp/up/objects/$h"; done
  for p in "$rel"/patches/*.zst; do [ -e "$p" ] && ln -s "$p" "$tmp/up/patches/"; done
  tar -C "$tmp/up" -chf "$tmp/objects.tar" objects patches
  echo "update: $(ls "$tmp/up/objects" | wc -l) new objects, $(ls "$tmp/up/patches" | wc -l) patches, $(du -h "$tmp/objects.tar" | cut -f1)"
  update=(-F "manifest=@$rel/manifest;type=text/plain" -F "objects=@$tmp/objects.tar;type=application/x-tar")
fi
echo "uploading $name ($(du -h "$iso" | cut -f1)) to $API as alpha"
code=$(curl -sS -o "$tmp/out" -w '%{http_code}' --retry 2 --proto '=https' --tlsv1.2 --max-redirs 0 \
  -H @"$tmp/auth" \
  --form-string "version=$VERSION" --form-string channel=alpha --form-string "notes=${NOTES:-}" \
  -F "file=@$tmp/$name;type=application/octet-stream" \
  "${update[@]}" \
  "$API/api/v1/os/releases")
cat "$tmp/out"; echo
case "$code" in
  201) grep -q '"published":true' "$tmp/out" && echo "published: https://pkg.zandex.org/releases/" \
         || echo "uploaded; it waits for review (the token is not a trusted source)" ;;
  *) echo "upload failed: HTTP $code" >&2; exit 1 ;;
esac
