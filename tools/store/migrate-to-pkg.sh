#!/usr/bin/env bash
# Moves the old hippo Store's items to pkg.zandex.org: uploads each item's
# current archive (as the old catalog names it) to dev.zandex.org as a version.
# Run on hippo. The apps must already exist on dev.zandex.org with the same ids
# (the token API cannot make them); `meta` prints what to enter for each.
#
#   tools/store/migrate-to-pkg.sh meta [ID...]     the dashboard fields per item
#   tools/store/migrate-to-pkg.sh upload [ID...]   upload (all items by default)
#   tools/store/migrate-to-pkg.sh state            the state of each upload
#
#   ZANDEX_TOKEN_FILE  a file holding a dev.zandex.org token for these apps
#                      (default ~/.zandex-token; the token never goes on a
#                      command line)
#   OLD_STORE          the old store root (default /srv/instantos-store)
#   OLD_ITEMS          the old items' metadata (default /root/store-items)
set -euo pipefail
API=https://dev.zandex.org
OLD_STORE="${OLD_STORE:-/srv/instantos-store}"
OLD_ITEMS="${OLD_ITEMS:-/root/store-items}"
TOKEN_FILE="${ZANDEX_TOKEN_FILE:-$HOME/.zandex-token}"
STATE="${MIGRATE_STATE:-$HOME/.zandex-migrate}"   # id<TAB>version<TAB>release id
# dependencies before what needs them, small before large
ORDER=(libcxx ncurses readline lua ninja git c-examples gcc node ladybird chromium)

cat_field() { # id field -> value from the old catalog
  awk -v id="[$1]" -v f="$2=" '$0==id{on=1;next} /^\[/{on=0} on && index($0,f)==1{print substr($0,length(f)+1); exit}' \
    "$OLD_STORE/catalog"
}
meta_field() { sed -n "s/^$2=//p" "$OLD_ITEMS/$1/meta" | head -1; }
ids() { if [ $# -gt 0 ]; then printf '%s\n' "$@"; else printf '%s\n' "${ORDER[@]}"; fi; }

cmd="${1:-}"; shift || true
case "$cmd" in
meta)
  for id in $(ids "$@"); do
    echo "== $id"
    for f in kind name category summary description publisher license icon tone depends devices; do
      # user-visible text says Zandex; the dashboard's tones lack orange
      v="$(meta_field "$id" "$f" | sed 's/InstantOS/Zandex/g')"
      [ "$f" = tone ] && [ "$v" = orange ] && v=amber
      if [ -n "$v" ]; then printf '  %-11s %s\n' "$f" "$v"; fi
    done
  done ;;
upload)
  [ -s "$TOKEN_FILE" ] || { echo "no token in $TOKEN_FILE" >&2; exit 2; }
  tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
  printf 'Authorization: Bearer %s\n' "$(tr -d '\r\n' < "$TOKEN_FILE")" > "$tmp/auth"
  touch "$STATE"
  for id in $(ids "$@"); do
    version="$(cat_field "$id" version)"; file="$(cat_field "$id" file)"; sum="$(cat_field "$id" sha256)"
    [ -n "$version" ] && [ -n "$file" ] || { echo "$id: not in the old catalog" >&2; exit 1; }
    if awk -F'\t' -v i="$id" -v v="$version" '$1==i && $2==v{f=1} END{exit !f}' "$STATE"; then
      echo "$id $version: sent already"; continue
    fi
    archive="$OLD_STORE/$file"
    echo "$sum  $archive" | sha256sum -c --quiet || { echo "$id: $archive does not match the catalog" >&2; exit 1; }
    echo "$id $version: uploading $(du -h "$archive" | cut -f1)"
    code=$(curl -sS -o "$tmp/out" -w '%{http_code}' --retry 2 --proto '=https' --tlsv1.2 --max-redirs 0 \
      -H @"$tmp/auth" --form-string "version=$version" --form-string "notes=Moved from the old Store" \
      -F "file=@$archive;type=application/gzip" "$API/api/v1/apps/$id/releases")
    if [ "$code" != 201 ]; then echo "$id: HTTP $code: $(head -c 400 "$tmp/out")" >&2; exit 1; fi
    rid="$(grep -o '"id":[0-9]*' "$tmp/out" | head -1 | cut -d: -f2)"
    st="$(grep -o '"state":"[a-z]*"' "$tmp/out" | head -1 | cut -d'"' -f4)"
    printf '%s\t%s\t%s\n' "$id" "$version" "$rid" >> "$STATE"
    echo "$id $version: release $rid, $st"
  done ;;
state)
  [ -s "$TOKEN_FILE" ] || { echo "no token in $TOKEN_FILE" >&2; exit 2; }
  tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
  printf 'Authorization: Bearer %s\n' "$(tr -d '\r\n' < "$TOKEN_FILE")" > "$tmp/auth"
  while IFS=$'\t' read -r id version rid; do
    st="$(curl -sS -H @"$tmp/auth" "$API/api/v1/releases/$rid" | grep -o '"state":"[a-z]*"\|"reason":"[^"]*"' | tr '\n' ' ')"
    echo "$id $version (#$rid): $st"
  done < "$STATE" ;;
*) sed -n '2,16p' "$0"; exit 2 ;;
esac
