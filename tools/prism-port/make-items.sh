#!/usr/bin/env bash
# Stages the Store items `qt6` and `prismlauncher` (plans/prism.md step 5) from
# tools/build-qt.sh's and tools/build-prism.sh's stages (run on hippo):
#
#   build/qt6/item/files/lib/libQt6*.so*        Qt 6's libraries
#   build/qt6/item/files/lib/qt6/plugins/       zandex (the platform), image
#                                               formats, icon engines, TLS
#   build/prismlauncher/item/files/PrismLauncher/  the app (/Apps/PrismLauncher):
#       app.json, prismlauncher.svg, prismlauncher.app (the bundle launcher),
#       stuff/bin/prismlauncher (tools/prism-port/bundle: the library path),
#       stuff/libexec/prismlauncher, stuff/share/PrismLauncher/*.jar
#
# Publish with tools/store/publish-items.sh qt6 prismlauncher.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
QT_PORT="${QT_PORT:-$HOME/qt-port}"
PRISM_PORT="${PRISM_PORT:-$HOME/prism-port}"
QT_REV="${QT_REV:-1}" PRISM_REV="${PRISM_REV:-1}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
qtlib="$QT_PORT/stage/usr/lib"
[ -f "$qtlib/libQt6Core.so.6" ] || { echo "no Qt (tools/build-qt.sh)" >&2; exit 2; }
[ -x "$PRISM_PORT/stage/usr/bin/prismlauncher" ] || { echo "no Prism (tools/build-prism.sh)" >&2; exit 2; }
qtver="$(readlink -f "$qtlib/libQt6Core.so.6" | sed 's/.*\.so\.//')"

item="$ROOT/build/qt6/item"
rm -rf "$item"; mkdir -p "$item/files/lib/qt6"
cp -a "$qtlib"/libQt6*.so* "$item/files/lib/"
cp -a "$qtlib/qt6/plugins" "$item/files/lib/qt6/"
find "$item/files" -name "*.so*" -type f -exec llvm-strip --strip-unneeded {} +
chmod -R u=rwX,go=rX "$item/files"
cat > "$item/meta" <<META
kind=package
name=Qt 6
version=$qtver-$QT_REV
summary=The Qt 6 libraries for Zandex: widgets, networking, SVG, images
description=Qt $qtver's Core, Gui, Widgets, Network (TLS through the system's OpenSSL), Concurrent, Xml, OpenGL (ES 2 on Mesa), Svg, NetworkAuth and image formats, with a platform plugin of Zandex's own: windows, menus and popups on the compositor, the clipboard, fullscreen, the system's fonts. For Qt programs such as Prism Launcher.
category=Libraries
publisher=The Qt Company
license=LGPL-3.0
depends=libcxx
icon=code
tone=green
META

item="$ROOT/build/prismlauncher/item"
pver="$(for p in MAJOR MINOR PATCH; do sed -n "s/^set(Launcher_VERSION_$p \([0-9]*\))/\1/p" "$PRISM_PORT/src/prism/CMakeLists.txt"; done | paste -sd.)"
[[ "$pver" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "no Prism version in its CMakeLists.txt" >&2; exit 2; }
rm -rf "$item"
b="$item/files/PrismLauncher"; st="$b/stuff"
mkdir -p "$st/bin" "$st/libexec" "$st/share/PrismLauncher" "$st/share/doc"
cp "$ROOT/tools/prism-port/bundle/app.json" "$b/app.json"
cp "$PRISM_PORT/src/prism/program_info/org.prismlauncher.PrismLauncher.svg" "$b/prismlauncher.svg"
"$ROOT/tools/ladybird-port/instantos-cc" -O2 -o "$b/prismlauncher.app" "$ROOT/outside/iUserApps/bundle-launcher/launcher.c"
llvm-strip "$b/prismlauncher.app"
install -m 755 "$ROOT/tools/prism-port/bundle/prismlauncher" "$st/bin/prismlauncher"
llvm-strip -o "$st/libexec/prismlauncher" "$PRISM_PORT/stage/usr/bin/prismlauncher"
cp "$PRISM_PORT/stage/usr/share/PrismLauncher"/*.jar "$st/share/PrismLauncher/"
cp "$PRISM_PORT/src/prism/COPYING.md" "$st/share/doc/COPYING.md"
find "$item" -type d -exec chmod 755 {} +
find "$item" -type f -exec chmod 644 {} +
chmod 755 "$b/prismlauncher.app" "$st/bin/prismlauncher" "$st/libexec/prismlauncher"
cat > "$item/meta" <<META
kind=app
name=Prism Launcher
version=$pver-$PRISM_REV
summary=Minecraft launcher: instances, versions, mods and Microsoft accounts
description=Prism Launcher $pver: any Minecraft version in instances of its own, mod loaders and mods from Modrinth and CurseForge, resource packs, worlds and screenshots per instance, Microsoft sign-in. On Zandex it starts the game with LWJGL and JNA built for Zandex (lwjgl-natives, jna) and the Java the version needs (jdk21 for 1.17-1.21, jdk25 for 26.x). Without a Microsoft account that owns Minecraft it plays the demo.
category=Games
publisher=Prism Launcher Contributors
license=GPL-3.0
depends=qt6,lwjgl-natives,jna,jdk21,jdk25
icon=gamepad
tone=green
META
du -sh "$ROOT/build/qt6/item" "$item"
