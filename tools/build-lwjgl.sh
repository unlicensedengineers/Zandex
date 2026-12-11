#!/usr/bin/env bash
# LWJGL's own natives for Zandex (plans/java.md step 2), built on hippo: the
# lwjgl3 tag's generator (Kotlin templates -> C) and its ant native build for
# Linux, with ${gcc.prefix}gcc pointed at wrappers over the Ladybird port's
# instantos-cc (clang 20 over mlibc), offline (no prebuilt dependencies).
# Mojang's natives are glibc's; these replace them (-Dorg.lwjgl.librarypath).
#
# Only the modules Minecraft uses are on: LWJGL's own libraries (liblwjgl,
# _opengl, _stb, and _tinyfd for 3.3.x, _vma for 3.4.x); glfw, openal,
# jemalloc, freetype, sdl, shaderc and spvc load third-party libraries that are
# built on their own (tools/build-lwjgl-deps.sh).
#
#   tools/build-lwjgl.sh            LWJGL=3.3.3 (Minecraft 1.21.x) | 3.4.1 (26.1-26.2) | 3.4.3 (26.3+)
#   -> ~/lwjgl-port/out/$LWJGL/*.so
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
V="${LWJGL:-3.3.3}"
WORK="${WORK:-$HOME/lwjgl-port}"
SRC="$WORK/lwjgl3-$V"
OUT="$WORK/out/$V"
T="$ROOT/tools/ladybird-port"
export PATH="/usr/lib/llvm-20/bin:$PATH"
export JAVA_HOME="${BOOT_JDK:-/usr/lib/jvm/java-21-openjdk-amd64}"
command -v ant >/dev/null || { echo "no ant (apt install ant)" >&2; exit 2; }
[ -f "$ROOT/build/mlibc-root/lib/libc.so" ] || { echo "mlibc is not built (tools/build-mlibc.sh)" >&2; exit 2; }

mkdir -p "$WORK"
[ -d "$SRC" ] || git -c advice.detachedHead=false clone -q --depth 1 --branch "$V" https://github.com/LWJGL/lwjgl3.git "$SRC"
python3 "$ROOT/tools/lwjgl-port/patch-lwjgl.py" "$SRC"

# Linux's UAPI headers after mlibc's (-idirafter): core's liburing wants
# linux/swab.h and friends.
KH="$WORK/kernel-headers"
if [ ! -f "$KH/linux/swab.h" ]; then
  mkdir -p "$KH"
  cp -r /usr/include/linux /usr/include/asm-generic "$KH/"
  cp -r /usr/include/x86_64-linux-gnu/asm "$KH/"
fi

# ${gcc.prefix}gcc / g++ / strip: instantos-cc without LTO (lld would need the
# LLVM plugin path; LWJGL's libraries gain little from it). VMA's header trips
# clang's nullability warning, which LWJGL's -Werror makes an error.
BIN="$WORK/bin"
mkdir -p "$BIN"
for tool in gcc g++; do
  real="$T/instantos-cc"; [ "$tool" = g++ ] && real="$T/instantos-c++"
  cat > "$BIN/zandex-$tool" <<EOF
#!/bin/bash
# LWJGL's build greps the version line for "gcc".
[ "\$1" = --version ] && { echo "zandex-$tool (clang 20 for Zandex, over mlibc)"; exit 0; }
args=()
for a in "\$@"; do case "\$a" in -flto*) ;; *) args+=("\$a") ;; esac; done
exec "$real" -D__INSTANTOS__ -idirafter "$KH" -include "$ROOT/tools/lwjgl-port/zandex-lwjgl.h" -Wno-nullability-completeness "\${args[@]}"
EOF
  chmod 755 "$BIN/zandex-$tool"
done
ln -sf "$(command -v llvm-strip)" "$BIN/zandex-strip"

# libGL.so.1: a shim over EGL (tools/lwjgl-port/libgl-shim.c), which
# liblwjgl_opengl links against and ships beside.
MESA="$ROOT/build/mesa-root"
[ -f "$MESA/lib/mlibc/libEGL.so.1" ] || { echo "Mesa is not built (tools/build-mesa.sh)" >&2; exit 2; }
GLDIR="$WORK/libgl-shim"
mkdir -p "$GLDIR"
"$T/instantos-cc" -shared -fPIC -O2 -fvisibility=hidden -Wl,-soname,libGL.so.1   -o "$GLDIR/libGL.so.1" "$ROOT/tools/lwjgl-port/libgl-shim.c" -L"$MESA/lib/mlibc" -l:libEGL.so.1

# libffi, which core links statically (LWJGL fetches a prebuilt one, which is
# glibc's): upstream's release whose ffi.h LWJGL carries (3.4.x needs 3.5's
# ffi_get_version, 3.4.3 3.7's ffi_call_plan), PIC, closures from mmap'd RWX
# pages rather than the static trampolines (which need a temporary file).
case "$V" in
  3.3.*) FFI_V=3.4.6 ;;
  *) FFI_V="$(sed -n 's/^#define FFI_VERSION_STRING "\(.*\)"$/\1/p' "$SRC/modules/lwjgl/core/src/main/c/libffi/ffi.h")" ;;
esac
[ -n "$FFI_V" ] || { echo "no libffi version in LWJGL's ffi.h" >&2; exit 1; }
FFI="$WORK/libffi-$FFI_V"
if [ ! -f "$FFI/build/.libs/libffi.a" ]; then
  [ -d "$FFI" ] || curl -sSL "https://github.com/libffi/libffi/releases/download/v$FFI_V/libffi-$FFI_V.tar.gz" | tar -xz -C "$WORK"
  mkdir -p "$FFI/build"
  (cd "$FFI/build" && CC="$T/instantos-cc" CFLAGS="-O2 -fPIC" ../configure -q --host=x86_64-unknown-linux-musl      --disable-shared --enable-static --with-pic --disable-exec-static-tramp --disable-docs --disable-multi-os-directory &&
   make -s -j"${JOBS:-6}")
fi

# Every binding off but what Minecraft loads.
want="egl opengl opengles stb tinyfd vma vulkan glfw openal jemalloc freetype harfbuzz sdl shaderc spvc"
off=()
for b in $(grep -o 'binding\.[a-z0-9_]*" value="true"' "$SRC/config/build-bindings.xml" | sed 's/binding\.\([a-z0-9_]*\)".*/\1/' | sort -u); do
  case " $want " in *" $b "*) ;; *) off+=("-Dbinding.$b=false") ;; esac
done

cd "$SRC"
# The generator (Kotlin; ant downloads kotlinc and the build's other tools),
# then the natives with no prebuilt dependencies fetched.
ant -q compile-templates
# JNI.java is generated from the bindings that are on: start clean each time.
ant -q clean-generated clean-java clean-native
mkdir -p bin/libs/native/linux/x64/org/lwjgl
cp "$FFI/build/.libs/libffi.a" bin/libs/native/linux/x64/org/lwjgl/libffi.a
LWJGL_BUILD_OFFLINE=true ant -Dgcc.prefix="$BIN/zandex-" -Dbuild.offline=true -Dgcc.libpath.opengl="$GLDIR" "${off[@]}" compile-native

rm -rf "$OUT"; mkdir -p "$OUT"
for lib in liblwjgl liblwjgl_opengl liblwjgl_stb liblwjgl_tinyfd liblwjgl_vma; do
  f="$(find bin/libs/native/linux/x64 -name "$lib.so" | head -1)"
  if [ -n "$f" ]; then cp "$f" "$OUT/"; fi
done
cp "$GLDIR/libGL.so.1" "$OUT/"
ls -la "$OUT"
