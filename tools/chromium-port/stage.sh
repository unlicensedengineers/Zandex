#!/bin/bash
# Puts Chromium's programs and data into ROOT/usr/lib/chromium (stripped), the
# test pages into ROOT/cr and the fonts at ROOT/test_fonts: the root disk of
# run-suite.sh and run-desktop.sh.
#
#   stage.sh ROOT        PORT, OUT as build.sh
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
: "${PORT:=$HOME/chromium-port}" "${OUT:=out/instantos}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
src="${CR_SRC:-$(if [ -d "$PORT/src-chrome" ]; then echo "$PORT/src-chrome"; else echo "$PORT/src"; fi)}"; B="$src/$OUT"; root="$1"; app="$root/usr/lib/chromium"
mkdir -p "$root"/{usr/bin,usr/lib,etc,tmp,bin,lib,dev,proc,sys,root,cr} "$app"
for bin in content_shell headless_shell chrome chrome_crashpad_handler; do
  [ -f "$B/$bin" ] && llvm-strip -o "$app/$bin" "$B/$bin"
done
# Chromium loads ANGLE (libEGL, libGLESv2), the Vulkan loader and SwiftShader
# from the program's own directory; libtest_trace_processor.so is a NEEDED one.
for so in "$B"/*.so "$B"/*.so.1; do llvm-strip -o "$app/${so##*/}" "$so"; done
[ -f "$app/libtest_trace_processor.so" ] && cp "$app/libtest_trace_processor.so" "$root/usr/lib/"
for f in icudtl.dat snapshot_blob.bin v8_context_snapshot.bin vk_swiftshader_icd.json "$B"/*.pak; do
  f="${f##*/}"; [ -f "$B/$f" ] && cp "$B/$f" "$app/"
done
[ -d "$B/locales" ] && cp -a "$B/locales" "$app/"
cp -a "$here/pages/." "$root/cr/"
# Fonts: Chromium's test fonts (Arimo, Tinos, Cousine, DejaVu, Noto CJK ...)
# and their fonts.conf, which names /test_fonts. content_shell's web-test mode
# looks under FONTCONFIG_SYSROOT (its own directory), anything else at the root.
# Chromium's test fonts (and their fonts.conf) are content_shell's data; a
# tree that built only chrome makes them here.
[ -d "$B/test_fonts" ] && [ -f "$B/etc/fonts/fonts.conf" ] || \
  "$src/third_party/ninja/ninja" -C "$B" third_party/test_fonts:test_fonts etc/fonts/fonts.conf >/dev/null
cp -a "$B/etc" "$B/test_fonts" "$app/"
ln -sfn /usr/lib/chromium/test_fonts "$root/test_fonts"
echo "InstantOS ext4 in-OS test seed" > "$root/readme.txt"   # what the kernel's ext4 self-test reads
