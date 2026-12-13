#!/usr/bin/env bash
# Makes a system update's files from a built tree (plans/update-service.md,
# "Deltas"), for tools/ci/publish-alpha.sh to send beside the ISO:
#
#   build/release/manifest          build/system-manifest plus a "p FROM TO SIZE"
#                                   line for each patch below
#   build/release/objects/SHA256    gzip -9n of every file of the tree
#   build/release/patches/FROM-TO.zst  zstd --patch-from=OLD NEW for each file
#                                   over PATCH_MIN bytes that changed since one
#                                   of the last PATCH_BACK releases of the channel
#
# The older files come from pkg.zandex.org (UPDATE_URL): updates.json, their
# manifests and objects, all public. No token is needed here.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD="${BUILD:-$ROOT/build}"
OUT="${OUT:-$BUILD/release}"
UPDATE_URL="${UPDATE_URL:-https://pkg.zandex.org/releases}"
PATCH_MIN="${PATCH_MIN:-262144}"
PATCH_BACK="${PATCH_BACK:-5}"
manifest="$BUILD/system-manifest"
entries="$BUILD/initrd-entries.txt"
[ -s "$manifest" ] && [ -s "$entries" ] || { echo "no $manifest: build the ISO first" >&2; exit 2; }
command -v zstd >/dev/null || { echo "zstd is needed for the patches" >&2; exit 2; }

rm -rf "$OUT"; mkdir -p "$OUT/objects" "$OUT/patches" "$OUT/old"
version="$(sed -n 's/^version //p' "$manifest")"
channel="$(sed -n 's/^channel //p' "$manifest")"

# path -> host file (the last entry wins, as in mkInitrd)
declare -A host
while IFS= read -r line; do
  [ -n "$line" ] && host["${line%%:*}"]="${line#*:}"
done < "$entries"

# every file of the tree as an object
declare -A newhash
while read -r kind sha size mode path; do
  [ "$kind" = f ] || continue
  newhash["$path"]="$sha"
  [ -e "$OUT/objects/$sha" ] && continue
  gzip -9n < "${host[$path]}" > "$OUT/objects/$sha"
done < "$manifest"
echo "update $version ($channel): ${#newhash[@]} files, $(ls "$OUT/objects" | wc -l) objects, $(du -sh "$OUT/objects" | cut -f1)"

# patches against the last releases of the channel
cp "$manifest" "$OUT/manifest"
feed="$OUT/old/updates.json"
if curl -fsS -m 60 --proto '=https' --tlsv1.2 "$UPDATE_URL/updates.json" -o "$feed" 2>/dev/null; then
  mapfile -t olds < <(python3 - "$feed" "$channel" "$version" "$PATCH_BACK" <<'PY'
import json, sys
feed, channel, version, back = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])
rel = [r for r in json.load(open(feed))["releases"] if r["channel"] == channel and r["version"] != version]
for r in rel[:back]:
    print(r["version"], r["manifest"]["sha256"])
PY
)
  declare -A made
  for line in "${olds[@]}"; do
    read -r oldver oldsha <<<"$line"
    m="$OUT/old/$oldver.manifest"
    curl -fsS -m 120 --proto '=https' --tlsv1.2 "$UPDATE_URL/$oldver/manifest" -o "$m" || continue
    [ "$(sha256sum < "$m" | cut -d' ' -f1)" = "$oldsha" ] || { echo "$oldver: its manifest has another hash" >&2; continue; }
    while read -r kind sha size mode path; do
      [ "$kind" = f ] || continue
      new="${newhash[$path]:-}"
      [ -n "$new" ] && [ "$new" != "$sha" ] || continue
      [ "$(stat -c %s "${host[$path]}")" -ge "$PATCH_MIN" ] || continue
      [ -z "${made[$sha-$new]:-}" ] || continue
      made[$sha-$new]=1
      old="$OUT/old/$sha"
      if [ ! -e "$old" ]; then
        curl -fsS -m 600 --proto '=https' --tlsv1.2 "$UPDATE_URL/objects/${sha:0:2}/$sha" | gzip -dc > "$old.part" &&
          [ "$(sha256sum < "$old.part" | cut -d' ' -f1)" = "$sha" ] && mv "$old.part" "$old" || { rm -f "$old.part"; continue; }
      fi
      p="$OUT/patches/$sha-$new.zst"
      zstd -q -19 --long=27 --patch-from="$old" "${host[$path]}" -o "$p" || { rm -f "$p"; continue; }
      psize=$(stat -c %s "$p")
      # a patch only when it saves most of the object
      if [ "$psize" -ge $(( $(stat -c %s "$OUT/objects/$new") * 3 / 4 )) ]; then rm -f "$p"; continue; fi
      echo "p $sha $new $psize" >> "$OUT/manifest"
    done < "$m"
  done
else
  echo "no updates.json at $UPDATE_URL: no patches" >&2
fi
rm -rf "$OUT/old"
echo "patches: $(ls "$OUT/patches" | wc -l), $(du -sh "$OUT/patches" | cut -f1)"
