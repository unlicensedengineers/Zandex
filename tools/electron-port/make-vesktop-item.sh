#!/bin/bash
# Makes the Store item "vesktop" (an app: /Apps/Vesktop) on hippo: Vesktop
# (github.com/Vencord/Vesktop, GPL-3; its JavaScript built by `pnpm build` in
# VESKTOP_SRC) as resources/app beside our Electron, as stuff/lib/vesktop/
# vesktop; stuff/bin/vesktop (the flags and the GPU choice); the Chromium
# bundle's fonts with Noto Color Emoji. Its prebuilt native modules (glibc:
# libvesktop's D-Bus, venmic's PipeWire, uiohook's X11 keys, game detection)
# are left out; Vesktop loads each only when used and goes on without it.
# Lands in OUT (/root/store-items), or with BUNDLE_ONLY=DIR the bundle in DIR.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../.." && pwd)"
: "${PORT:=$HOME/chromium-port}" "${OUT:=/root/store-items}" "${ITEM_REV:=1}"
: "${VESKTOP_SRC:=$HOME/vesktop-port/src}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
FONTS="$PORT/src/third_party/test_fonts/test_fonts"
version="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["version"])' "$VESKTOP_SRC/package.json")"

if [ -n "${BUNDLE_ONLY:-}" ]; then item=""; bundle="$BUNDLE_ONLY"; rm -rf "$bundle"
else item="$OUT/vesktop"; rm -rf "$item"; bundle="$item/files/Vesktop"; fi
stuff="$bundle/stuff"; lib="$stuff/lib/vesktop"
mkdir -p "$stuff/bin" "$stuff/share/fonts" "$stuff/share/doc"
cp "$here/vesktop/app.json" "$bundle/app.json"
cp "$VESKTOP_SRC/build/icon.svg" "$bundle/vesktop.svg"
"$tree/tools/ladybird-port/instantos-cc" -O2 -o "$bundle/vesktop.app" "$tree/outside/iUserApps/bundle-launcher/launcher.c"
llvm-strip "$bundle/vesktop.app"
install -m 755 "$here/vesktop/vesktop" "$stuff/bin/vesktop"

bash "$here/electron-runtime.sh" "$lib" vesktop

# The app: what electron-builder packs (package.json's build.files)
app="$lib/resources/app"
mkdir -p "$app"
cp -a "$VESKTOP_SRC/dist" "$VESKTOP_SRC/static" "$VESKTOP_SRC/package.json" "$VESKTOP_SRC/LICENSE" "$app/"
rm -rf "$app/dist/js"/*.map "$app/static/dist"/*.node

# Fonts: the metric-compatible web fonts and colour emoji (Discord is full of it)
cp "$tree/tools/chromium-port/bundle/fonts.conf" "$stuff/share/fonts.conf"
for f in Arimo Tinos Cousine; do cp "$FONTS/$f"-*.ttf "$stuff/share/fonts/"; done
cp "$FONTS/NotoColorEmoji.ttf" "$stuff/share/fonts/"
cp "$VESKTOP_SRC/LICENSE" "$stuff/share/doc/LICENSE"

find "$bundle" -type d -exec chmod 755 {} +
chmod 755 "$bundle/vesktop.app" "$stuff/bin/vesktop"
[ -z "$item" ] && { du -sh "$bundle"; exit 0; }
cat > "$item/meta" <<META
kind=app
name=Vesktop
version=$version-$ITEM_REV
summary=Discord in its own window, with an open-source client
description=Vesktop $version, an open-source desktop client for Discord, on Zandex's Electron: servers, direct messages and notifications in a window of their own. It draws with the Intel GPU when the system has one. Vesktop brings Vencord's client plugins; most are off until you turn them on. Not yet: speaking in calls (Zandex has no microphone input yet), global keyboard shortcuts, game activity; listening to calls and screen sharing are untried.
category=Internet
publisher=Vencord contributors
license=GPL-3.0
icon=users
tone=violet
depends=
META
du -sh "$item"
