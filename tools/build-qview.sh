#!/bin/bash
# qView 7.1+ (an image viewer on Qt 6 Widgets; the commit after 7.1 that has
# its CMake build, 7.1 itself is qmake's) for Zandex, on hippo, against the
# Qt of tools/build-qt.sh, then the Store item `qview` (/Apps/qView: app.json,
# qview.svg, qview.app (the bundle launcher), stuff/bin/qview
# (tools/qview-port/bundle: the library path), stuff/libexec/qview).
# Publish with tools/store/publish-items.sh qview. QVIEW_REV: the item's revision.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
: "${QT_PORT:=$HOME/qt-port}"
: "${WORK:=$HOME/qview-port}"
: "${MLIBC_ROOT:=$ROOT/build/mlibc-root}"
export MLIBC_ROOT
JOBS="${JOBS:-$(nproc)}"
QVIEW_REV="${QVIEW_REV:-1}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
qtstage="$QT_PORT/stage/usr"
mesa="$ROOT/build/mesa-root/lib/mlibc"
TAG=7.1 COMMIT=b8b993a5e0433ba7fa066e68d2346cc7dd1a7a8c   # 2026-11-04
[ -x "$qtstage/bin/qt-cmake" ] || { echo "no Qt stage (tools/build-qt.sh)" >&2; exit 2; }

src="$WORK/src/qView"
if [ "$(git -C "$src" rev-parse HEAD 2>/dev/null)" != "$COMMIT" ]; then
  rm -rf "$src"; mkdir -p "$src"
  git -C "$src" init -q
  git -C "$src" fetch -q --depth 1 https://github.com/jurplel/qView "$COMMIT"
  git -C "$src" checkout -q FETCH_HEAD
fi
[ "$(git -C "$src" rev-parse HEAD)" = "$COMMIT" ] || { echo "qView: not $COMMIT" >&2; exit 1; }

b="$WORK/build"
rm -rf "$b" "$WORK/stage"
"$qtstage/bin/qt-cmake" -S "$src" -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_STAGING_PREFIX="$WORK/stage/usr" \
  -DCMAKE_FIND_ROOT_PATH="$qtstage" -DNO_X11=ON \
  `# its QV_DISABLE_ONLINE_VERSION_CHECK is inverted: left OFF, the check is compiled out` \
  -DGLESv2_INCLUDE_DIR="$MLIBC_ROOT/include" -DGLESv2_LIBRARY="$mesa/libGLESv2.so" \
  -DEGL_INCLUDE_DIR="$MLIBC_ROOT/include" -DEGL_LIBRARY="$mesa/libEGL.so" \
  -DCMAKE_EXE_LINKER_FLAGS="-Wl,-rpath-link,$mesa -Wl,-rpath-link,$qtstage/lib" > "$WORK/configure.log"
cmake --build "$b" --parallel "$JOBS"
cmake --install "$b" > /dev/null

item="$ROOT/build/qview/item"
rm -rf "$item"
a="$item/files/qView"; st="$a/stuff"
mkdir -p "$st/bin" "$st/libexec" "$st/share/doc"
cp "$ROOT/tools/qview-port/bundle/app.json" "$a/app.json"
svg="$(find "$src/dist/linux/hicolor" -name '*.svg' | head -1)"
[ -n "$svg" ] && cp "$svg" "$a/qview.svg"
"$ROOT/tools/ladybird-port/instantos-cc" -O2 -o "$a/qview.app" "$ROOT/outside/iUserApps/bundle-launcher/launcher.c"
llvm-strip "$a/qview.app"
install -m 755 "$ROOT/tools/qview-port/bundle/qview" "$st/bin/qview"
llvm-strip -o "$st/libexec/qview" "$WORK/stage/usr/bin/qview"
cp "$src/LICENSE" "$st/share/doc/LICENSE"
find "$item" -type d -exec chmod 755 {} +
find "$item" -type f -exec chmod 644 {} +
chmod 755 "$a/qview.app" "$st/bin/qview" "$st/libexec/qview"
cat > "$item/meta" <<META
kind=app
name=qView
version=$TAG.1-$QVIEW_REV
summary=A minimal image viewer: open a picture, then flip through its folder
description=qView $TAG shows one picture with nothing around it: PNG, JPEG, GIF (animated), SVG, WebP, BMP and the other formats Qt reads. Arrow keys go through the folder, the wheel zooms, drag pans, and it rotates, mirrors, copies and opens the file's folder. A Qt 6 program on Zandex's own Qt platform.
category=Photo & video
publisher=jurplel
license=GPL-3.0
depends=qt6
icon=image
tone=violet
META
du -sh "$item"
