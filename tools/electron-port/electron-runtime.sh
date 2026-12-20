#!/bin/bash
# Copies our Electron (out/electron of the Chromium port's tree, build.sh)
# into DIR as the program NAME, with what it loads beside it: the snapshots,
# ICU, paks, locales and its shared libraries, stripped. Used by the items'
# make-*-item.sh scripts.
#
#   electron-runtime.sh DIR NAME
set -euo pipefail
: "${PORT:=$HOME/chromium-port}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
B="$PORT/src/out/electron"
dir="$1"; name="$2"
mkdir -p "$dir/locales"
llvm-strip -o "$dir/$name" "$B/electron"
for f in icudtl.dat snapshot_blob.bin v8_context_snapshot.bin resources.pak \
         chrome_100_percent.pak chrome_200_percent.pak vk_swiftshader_icd.json; do
  [ -f "$B/$f" ] && cp "$B/$f" "$dir/"
done
for so in "$B"/*.so "$B"/*.so.1; do
  [ -f "$so" ] && head -c4 "$so" | grep -q ELF && llvm-strip -o "$dir/${so##*/}" "$so"
done
cp "$B"/locales/*.pak "$dir/locales/"
chmod 755 "$dir/$name"
