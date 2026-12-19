#!/bin/bash
# The root disk for the Electron checks: Electron (stripped) and its data in
# ROOT/usr/lib/electron, the hello app in ROOT/usr/lib/electron-hello, and
# Chromium's test fonts (from the Chromium port's build) at ROOT/test_fonts.
#   stage.sh ROOT      PORT, OUT (out/electron), CR_OUT (out/instantos)
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
: "${PORT:=$HOME/chromium-port}" "${OUT:=out/electron}" "${CR_OUT:=out/instantos}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
B="$PORT/src/$OUT"; root="$1"; app="$root/usr/lib/electron"
mkdir -p "$root"/{usr/bin,usr/lib,etc,tmp,bin,lib,dev,proc,sys,root} "$app"
llvm-strip -o "$app/electron" "$B/electron"
for so in "$B"/*.so "$B"/*.so.1; do
  # build-time leftovers (libelectron_resource_allowlist_inputs.so) are not ELF
  [ -f "$so" ] && { llvm-strip -o "$app/${so##*/}" "$so" 2>/dev/null || rm -f "$app/${so##*/}"; }
done
for f in icudtl.dat snapshot_blob.bin v8_context_snapshot.bin vk_swiftshader_icd.json "$B"/*.pak; do
  f="${f##*/}"; [ -f "$B/$f" ] && cp "$B/$f" "$app/"
done
cp -a "$B/locales" "$B/resources" "$app/"
cp -a "$here/hello" "$root/usr/lib/electron-hello"
C="$PORT/src/$CR_OUT"
cp -a "$C/etc" "$C/test_fonts" "$app/"
ln -sfn /usr/lib/electron/test_fonts "$root/test_fonts"
echo "InstantOS ext4 in-OS test seed" > "$root/readme.txt"
