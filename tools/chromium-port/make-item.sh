#!/bin/bash
# Makes the Store item "chromium" (an app: /Apps/Chromium) from the chrome
# build (build.sh chrome, on hippo). The bundle is app.json, chromium.svg,
# chromium.app (the bundle launcher) and stuff/: bin/chrome with its paks,
# ICU data, V8 snapshot, locales, Vulkan loader and SwiftShader, the
# Widevine CDM's loader (libzandex-cdm.so; never the CDM itself),
# bin/chromium (the flags and the GPU choice), share/fonts.conf
# with the metric-compatible web fonts (Arimo, Tinos, Cousine: Apache 2.0) and
# Noto Color Emoji (OFL). Lands in OUT (/root/store-items), from where
# tools/store/publish.py takes it.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../.." && pwd)"
: "${PORT:=$HOME/chromium-port}" "${OUT:=/root/store-items}" "${BUILD_OUT:=out/instantos}"
# The item's own revision: a new one makes the Store offer an update.
: "${ITEM_REV:=8}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
src="${CR_SRC:-$(if [ -d "$PORT/src-chrome" ]; then echo "$PORT/src-chrome"; else echo "$PORT/src"; fi)}"; B="$src/$BUILD_OUT"
version="$(. "$src/chrome/VERSION"; echo "$MAJOR.$MINOR.$BUILD.$PATCH")"

item="$OUT/chromium"; rm -rf "$item"
bundle="$item/files/Chromium"; stuff="$bundle/stuff"
mkdir -p "$stuff/bin" "$stuff/share/fonts" "$stuff/share/doc"
cp "$here/bundle/app.json" "$bundle/app.json"
cp "$tree/assets/icons/chromium.svg" "$bundle/chromium.svg"
"$tree/tools/ladybird-port/instantos-cc" -O2 -o "$bundle/chromium.app" "$tree/outside/iUserApps/bundle-launcher/launcher.c"
llvm-strip "$bundle/chromium.app"

llvm-strip -o "$stuff/bin/chrome" "$B/chrome"
install -m 755 "$here/bundle/chromium" "$stuff/bin/chromium"
for f in icudtl.dat snapshot_blob.bin v8_context_snapshot.bin resources.pak \
         chrome_100_percent.pak chrome_200_percent.pak vk_swiftshader_icd.json; do
  [ -f "$B/$f" ] && cp "$B/$f" "$stuff/bin/"
done
# ANGLE (in chrome) loads Chromium's Vulkan loader and SwiftShader from here.
for so in libvulkan.so.1 libvk_swiftshader.so; do llvm-strip -o "$stuff/bin/$so" "$B/$so"; done
# The Widevine CDM's loader (cdm-shim; plans/widevine.md). Not the CDM:
# Chromium's component updater fetches that on the user's machine.
OUT="$here/cdm-shim/out-zandex" bash "$here/cdm-shim/build.sh" zandex > /dev/null
llvm-strip -o "$stuff/bin/libzandex-cdm.so" "$here/cdm-shim/out-zandex/libzandex-cdm.so"
mkdir -p "$stuff/bin/locales"
cp "$B"/locales/*.pak "$stuff/bin/locales/"

cp "$here/bundle/fonts.conf" "$stuff/share/fonts.conf"
# Chromium's test fonts (and their fonts.conf) are content_shell's data; a
# tree that built only chrome makes them here.
[ -d "$B/test_fonts" ] && [ -f "$B/etc/fonts/fonts.conf" ] || \
  "$src/third_party/ninja/ninja" -C "$B" third_party/test_fonts:test_fonts etc/fonts/fonts.conf >/dev/null
for f in Arimo Tinos Cousine; do cp "$B/test_fonts/$f"-*.ttf "$stuff/share/fonts/"; done
cp "$B/test_fonts/NotoColorEmoji.ttf" "$stuff/share/fonts/"
cp "$src/LICENSE" "$stuff/share/doc/LICENSE"

cat > "$item/meta" <<META
kind=app
name=Chromium
version=$version-$ITEM_REV
summary=The open-source browser Chrome is built on
description=Chromium $version with Chrome's own window: tabs, the address bar, bookmarks, history, downloads and settings, profiles kept in your home folder. On InstantOS it draws with the Intel GPU when the system has one, handing its frames to the desktop without a copy (else on the CPU), and plays sound through the system's mixer. It plays DRM-protected video and music (Widevine, which Chromium downloads from Google itself); no video acceleration yet.
category=Internet
publisher=The Chromium Authors
license=BSD 3-Clause
icon=globe
tone=blue
META
find "$item" -type d -exec chmod 755 {} +
find "$item" -type f -exec chmod 644 {} +
chmod 755 "$bundle/chromium.app" "$stuff/bin/chrome" "$stuff/bin/chromium"
du -sh "$item"
