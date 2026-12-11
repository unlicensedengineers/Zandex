#!/usr/bin/env bash
# Publishes items built here (build/<id>/item: meta + files/) to pkg.zandex.org
# through dev.zandex.org's dashboard API, signed in as an administrator: makes
# the app entry (or updates its details), uploads files/ as a reproducible
# .tar.gz version, and approves it. Run on hippo, items in dependency order.
#
#   tools/store/publish-items.sh ID...
#
#   ZANDEX_COOKIE_FILE  a file holding the zdx_session cookie's value (default
#                       ~/.zandex-cookie; never on a command line)
set -euo pipefail
API=https://dev.zandex.org
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
COOKIE_FILE="${ZANDEX_COOKIE_FILE:-$HOME/.zandex-cookie}"
[ -s "$COOKIE_FILE" ] || { echo "no cookie in $COOKIE_FILE" >&2; exit 2; }
[ $# -gt 0 ] || { echo "usage: $0 ID..." >&2; exit 2; }

tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
printf 'dev.zandex.org\tFALSE\t/\tTRUE\t0\tzdx_session\t%s\n' "$(tr -d '\r\n' < "$COOKIE_FILE")" > "$tmp/cookies"
chmod 600 "$tmp/cookies"
c() { curl -sS -m 600 --proto '=https' --tlsv1.2 -b "$tmp/cookies" "$@"; }
csrf="$(c "$API/api/me" | python3 -c 'import json,sys; print(json.load(sys.stdin)["csrf"])')" ||
  { echo "not signed in (the cookie expired?)" >&2; exit 1; }
printf 'X-CSRF: %s\n' "$csrf" > "$tmp/csrf"

for id in "$@"; do
  item="$ROOT/build/$id/item"
  [ -f "$item/meta" ] && [ -d "$item/files" ] || { echo "$id: no build/$id/item" >&2; exit 1; }
  version="$(sed -n 's/^version=//p' "$item/meta" | head -1)"
  # the dashboard's fields from the meta (Zandex in user-visible text, no orange tone)
  python3 - "$id" "$item/meta" > "$tmp/app.json" <<'PY'
import json, sys
meta = {}
for line in open(sys.argv[2], encoding="utf8"):
    if "=" in line:
        k, v = line.rstrip("\n").split("=", 1)
        meta[k] = v.replace("InstantOS", "Zandex")
meta.pop("version", None)
if meta.get("tone") == "orange":
    meta["tone"] = "amber"
print(json.dumps({"id": sys.argv[1], "kind": meta["kind"], "meta": meta}))
PY
  code=$(c -o "$tmp/out" -w '%{http_code}' -H @"$tmp/csrf" -H 'Content-Type: application/json' \
    --data-binary @"$tmp/app.json" "$API/api/apps")
  if [ "$code" = 409 ]; then
    python3 -c 'import json,sys; d=json.load(open(sys.argv[1])); print(json.dumps({"meta": d["meta"]}))' "$tmp/app.json" > "$tmp/put.json"
    code=$(c -o "$tmp/out" -w '%{http_code}' -X PUT -H @"$tmp/csrf" -H 'Content-Type: application/json' \
      --data-binary @"$tmp/put.json" "$API/api/apps/$id")
  fi
  case "$code" in 2*) echo "$id: entry ok";; *) echo "$id: entry failed $code $(head -c 300 "$tmp/out")" >&2; exit 1;; esac

  # files/ as the old Store packed them: sorted, owner 0, time 0
  tar -C "$item/files" --sort=name --owner=0 --group=0 --numeric-owner --mtime=@0 -cf - . |
    gzip -n -9 > "$tmp/$id.tar.gz"
  echo "$id $version: uploading $(du -h "$tmp/$id.tar.gz" | cut -f1)"
  code=$(c -o "$tmp/out" -w '%{http_code}' -H @"$tmp/csrf" --form-string "version=$version" \
    --form-string "notes=Ported to Zandex" -F "file=@$tmp/$id.tar.gz;type=application/gzip" "$API/api/apps/$id/releases")
  case "$code" in 2*) ;; *) echo "$id: upload failed $code $(head -c 300 "$tmp/out")" >&2; exit 1;; esac
  rid="$(python3 -c 'import json,sys; d=json.load(open(sys.argv[1])); print(d.get("id") or d.get("release",{}).get("id",""))' "$tmp/out")"
  [ -n "$rid" ] || { echo "$id: no release id in $(head -c 300 "$tmp/out")" >&2; exit 1; }
  code=$(c -o "$tmp/out" -w '%{http_code}' -X POST -H @"$tmp/csrf" -H 'Content-Type: application/json' -d '{}' \
    "$API/api/review/$rid/approve")
  case "$code" in 2*) echo "$id $version: release $rid published";;
    *) echo "$id: approve of release $rid failed $code $(head -c 300 "$tmp/out")" >&2; exit 1;; esac
done
