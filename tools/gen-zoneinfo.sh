#!/usr/bin/env bash
# Makes assets/zoneinfo: the time zones Settings offers (ilibcxx's
# timezone.hpp) as TZif files, compiled by zic from the host's tzdata. They
# are in the image as /System/Assets/zoneinfo, also /usr/share/zoneinfo.
# Run it (Linux or WSL, with tzdata and zic) when tzdata or the list changes.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SOURCE="${TZDATA:-/usr/share/zoneinfo/tzdata.zi}"
OUT="$ROOT/assets/zoneinfo"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
PATH="$PATH:/usr/sbin"

zic -b slim -d "$WORK/all" "$SOURCE"
grep -oE '^    \{ "[A-Za-z_/]+"' "$ROOT/outside/iUserApps/outside/ilibcxx/include/timezone.hpp" |
  cut -d'"' -f2 > "$WORK/names"
[ -s "$WORK/names" ]
mkdir -p "$WORK/out"
while read -r name; do
  install -D -m 644 "$WORK/all/$name" "$WORK/out/$name"
done < "$WORK/names"
rm -rf "$OUT"
cp -r "$WORK/out" "$OUT"
echo "$(wc -l < "$WORK/names") zones from $(head -1 "$SOURCE" | sed 's/^# version /tzdata /') in assets/zoneinfo"
