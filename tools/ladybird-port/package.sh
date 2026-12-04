#!/bin/bash
# Stages the built browser as the app bundle /Apps/Ladybird (plans/layout.md:
# app.json, ladybird.app, ladybird.svg, and the browser's tree in stuff/), and
# with TARBALL=file packs it (unpack at the root of an installed system).
#
#   package.sh STAGE_DIR      -> STAGE_DIR/Apps/Ladybird
#
#   PORT     the work directory (src, installed, build-gui); ~/ladybird
# Needs patchelf.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../.." && pwd)"
: "${PORT:=$HOME/ladybird}"
export MLIBC_ROOT="${MLIBC_ROOT:-$tree/build/mlibc-root}"
export PATH="/opt/tools/bin:/usr/lib/llvm-20/bin:$PATH"
B="$PORT/build-gui"; bundle="$1/Apps/Ladybird"; out="$bundle/stuff"
rm -rf "$bundle" "$1/opt/ladybird"; mkdir -p "$out"/{bin,lib,libexec,share/fonts,share/Lagom}
rmdir "$1/opt" 2>/dev/null || true
# The bundle: its manifest, icon, and ladybird.app, which runs stuff/bin/ladybird
# (outside/iUserApps/bundle-launcher).
cp "$here/app.json" "$bundle/app.json"
cp "$tree/assets/icons/globe.svg" "$bundle/ladybird.svg"
"$here/instantos-cc" -O2 -o "$bundle/ladybird.app" "$tree/outside/iUserApps/bundle-launcher/launcher.c"
llvm-strip "$bundle/ladybird.app"

# Libraries under their sonames, found beside each other before the system's
# (/lib/mlibc has an OpenSSL and a curl of other versions).
for f in "$PORT"/installed/x64-instantos/lib/*.so* "$B"/lib/*.so* \
         "$MLIBC_ROOT"/lib/libc++.so.1 "$MLIBC_ROOT"/lib/libc++abi.so.1 "$MLIBC_ROOT"/lib/libunwind.so.1; do
  [ -e "$f" ] || continue
  soname="$(llvm-readelf -d "$f" 2>/dev/null | sed -n 's/.*SONAME.*\[\(.*\)\].*/\1/p')"
  if [ -z "$soname" ] || [ -e "$out/lib/$soname" ]; then continue; fi
  # The Vulkan loader is the system's (/lib/mlibc, tools/build-vulkan-loader.sh:
  # the same version), beside the driver it finds through /etc/vulkan/icd.d.
  [ "$soname" = libvulkan.so.1 ] && continue
  llvm-strip -o "$out/lib/$soname" "$f"
  patchelf --set-rpath '$ORIGIN:/lib/mlibc' "$out/lib/$soname"
done
for f in "$B"/bin/*; do
  [ -f "$f" ] || continue
  name="${f##*/}"; dir=libexec
  case "$name" in ladybird|Hub) dir=bin ;; esac
  llvm-strip -o "$out/$dir/$name" "$f"
  patchelf --set-rpath '$ORIGIN/../lib:/lib/mlibc' "$out/$dir/$name"
done

# Only the libraries those need, and the ones opened with dlopen.
keep=" "
queue="$(echo "$out"/bin/* "$out"/libexec/* "$out"/lib/libavcodec-ladybird.so* "$out"/lib/libswresample-ladybird.so*)"
while [ -n "$queue" ]; do
  next=
  for f in $queue; do
    [ -f "$f" ] || continue
    for n in "${f##*/}" $(llvm-readelf -d "$f" | sed -n 's/.*NEEDED.*\[\(.*\)\].*/\1/p'); do
      [ -f "$out/lib/$n" ] || continue
      case "$keep" in *" $n "*) continue ;; esac
      keep="$keep$n "
      next="$next $out/lib/$n"
    done
  done
  queue="$next"
done
for f in "$out"/lib/*; do
  case "$keep" in *" ${f##*/} "*) ;; *) rm -f "$f" ;; esac
done

cp -r "$PORT"/src/Base/res/. "$out/share/Lagom/"
cp "$tree"/assets/fonts/*.ttf "$out/share/fonts/" 2>/dev/null || true
sed 's#/usr/share/fonts#/Apps/Ladybird/stuff/share/fonts#' "$here/fonts.conf" > "$out/share/fonts.conf"
du -sh "$bundle" | cut -f1
if [ -n "${TARBALL:-}" ]; then
  tar -C "$1" -czf "$TARBALL" Apps/Ladybird
  ls -la "$TARBALL"
fi
