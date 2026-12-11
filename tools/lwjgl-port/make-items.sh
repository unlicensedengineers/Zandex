#!/usr/bin/env bash
# Stages the Store items `lwjgl-natives` and `jna` from what tools/build-lwjgl.sh,
# tools/build-lwjgl-deps.sh, tools/build-sdl3.sh and tools/build-jna.sh left in
# ~/lwjgl-port/out (run on hippo, where they are built):
#
#   build/lwjgl-natives/item/files/lib/lwjgl/deps/   GLFW, SDL3 (LWJGL's), OpenAL
#                                                    Soft, jemalloc, FreeType,
#                                                    shaderc, SPIRV-Cross
#   build/lwjgl-natives/item/files/lib/lwjgl/V/      LWJGL V's own natives and
#                                                    the libGL shim, deps linked in
#   build/jna/item/files/lib/jna/V/libjnidispatch.so
#
# The `minecraft` command (tools/portablemc-port/minecraft) finds them under
# /usr or ~/.local. Publish with tools/store/publish-items.sh.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="${LWJGL_OUT:-$HOME/lwjgl-port/out}"
REV="${ITEM_REV:-2}"          # lwjgl-natives
JNA_REV="${JNA_REV:-1}"

item="$ROOT/build/lwjgl-natives/item"
rm -rf "$item"; mkdir -p "$item/files/lib/lwjgl/deps"
cp "$OUT/deps"/*.so "$item/files/lib/lwjgl/deps/"
versions=()
for d in "$OUT"/3.*/; do
  v="$(basename "$d")"; versions+=("$v")
  mkdir -p "$item/files/lib/lwjgl/$v"
  cp "$d"/*.so* "$item/files/lib/lwjgl/$v/"
  for f in "$OUT/deps"/*.so; do ln -s "../deps/$(basename "$f")" "$item/files/lib/lwjgl/$v/$(basename "$f")"; done
done
chmod -R u=rwX,go=rX "$item/files"
list="$(IFS=,; echo "${versions[*]}" | sed 's/,/, /g')"
cat > "$item/meta" <<EOF
kind=package
name=LWJGL natives
version=${versions[-1]}-$REV
summary=LWJGL's native libraries built for Zandex, for Minecraft
description=The native half of LWJGL $list (OpenGL, stb, tinyfd, VMA) with the libraries it loads: GLFW and SDL3 windows on the compositor with its pointer lock, OpenAL Soft playing through the system mixer, jemalloc, FreeType, shaderc and SPIRV-Cross. Java games bring LWJGL's Java classes; the minecraft command points them at these.
category=Games
publisher=LWJGL
license=BSD-3-Clause
depends=libcxx
icon=cube
tone=green
EOF

item="$ROOT/build/jna/item"
rm -rf "$item"; mkdir -p "$item/files/lib/jna"
jv=()
for d in "$OUT"/jna/*/; do
  v="$(basename "$d")"; jv+=("$v")
  mkdir -p "$item/files/lib/jna/$v"
  cp "$d/libjnidispatch.so" "$item/files/lib/jna/$v/"
done
chmod -R u=rwX,go=rX "$item/files"
list="$(IFS=,; echo "${jv[*]}" | sed 's/,/, /g')"
cat > "$item/meta" <<EOF
kind=package
name=JNA native dispatch
version=${jv[-1]}-$JNA_REV
summary=Java Native Access's native library built for Zandex
description=libjnidispatch for JNA $list, the library Java programs use to call C libraries without JNI code of their own. Minecraft uses it (through OSHI) to read system information; the minecraft command passes the right version to the game.
category=Developer tools
publisher=Java Native Access
license=Apache-2.0
icon=code
tone=blue
EOF

for i in lwjgl-natives jna; do
  printf '%s: %s (%s)\n' "$i" "$ROOT/build/$i/item" "$(du -sh "$ROOT/build/$i/item/files" | cut -f1)"
done
