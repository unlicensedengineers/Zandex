#!/usr/bin/env bash
# SDL3 for Zandex (plans/java.md step 3): LWJGL-CI's SDL fork at the tag of
# the LWJGL that binds it (LWJGL 3.4.3: SDL 3.4.14; Minecraft 26.3+ opens its
# window through it), cross-built against mlibc with drivers of our own
# (tools/sdl3-port: video through compositor windows with the pointer lock as
# relative mouse mode, OpenGL/GLES through Mesa's EGL, Vulkan surfaces as
# VK_INSTANTOS_surface through the system loader; sound through
# audio-manager). Installed into the sysroot, as libSDL3.so for LWJGL
# (~/lwjgl-port/out/deps, beside libglfw.so) and as the Store item `sdl3`
# (build/sdl3/item), plus build/sdl3/sdl3-check.
#
#   tools/build-sdl3.sh          (SDL_TAG=LWJGL-3.4.3)
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
export MLIBC_ROOT="${MLIBC_ROOT:-$BUILD_DIR/mlibc-root}"
WORK_DIR="${WORK_DIR:-$HOME/sdl3-port}"
LWJGL_OUT="${LWJGL_OUT:-$HOME/lwjgl-port/out/deps}"
PORT="$ROOT/tools/sdl3-port"
CC="$ROOT/tools/ladybird-port/instantos-cc"
JOBS="${JOBS:-$(nproc)}"
TAG="${SDL_TAG:-LWJGL-3.4.3}"
export PATH="/usr/lib/llvm-20/bin:$PATH"

for f in lib/crt1.o lib/libc.so include/instantos/window.h include/instantos/audio.h include/instantos/clipboard.h \
         include/EGL/egl.h include/GLES2/gl2.h; do
  [ -f "$MLIBC_ROOT/$f" ] || { printf '%s missing from the sysroot (tools/build-mlibc.sh, tools/build-sdl2.sh copies the GL headers)\n' "$f" >&2; exit 2; }
done

mkdir -p "$WORK_DIR"
src="$WORK_DIR/SDL-$TAG"
rm -rf "$src"
git -c advice.detachedHead=false clone -q --depth 1 --branch "$TAG" https://github.com/LWJGL-CI/SDL.git "$src"
version="$(sed -n 's/^#define SDL_\(MAJOR\|MINOR\|MICRO\)_VERSION *\([0-9]*\)$/\2/p' "$src/include/SDL3/SDL_version.h" | paste -sd.)"

mkdir -p "$src/src/video/zandex" "$src/src/audio/zandex"
cp "$PORT/video/SDL_zandexvideo.c" "$PORT/video/SDL_zandexvulkan.c" "$src/src/video/zandex/"
cp "$PORT/audio/SDL_zandexaudio.c" "$src/src/audio/zandex/"
python3 - "$src" <<'PY'
import sys, pathlib
src = pathlib.Path(sys.argv[1])
def edit(rel, old, new):
    p = src / rel
    t = p.read_text()
    if old not in t:
        sys.exit("patch-sdl3: %s: anchor not found: %r" % (rel, old))
    p.write_text(t.replace(old, new, 1))
# The drivers, first for __INSTANTOS__ (instantos-cc defines it).
edit("src/video/SDL_sysvideo.h", "extern VideoBootStrap OFFSCREEN_bootstrap;",
     "extern VideoBootStrap OFFSCREEN_bootstrap;\nextern VideoBootStrap ZANDEX_bootstrap;")
edit("src/video/SDL_video.c", "static VideoBootStrap *bootstrap[] = {\n",
     "static VideoBootStrap *bootstrap[] = {\n#ifdef __INSTANTOS__\n    &ZANDEX_bootstrap,\n#endif\n")
edit("src/audio/SDL_sysaudio.h", "extern AudioBootStrap DISKAUDIO_bootstrap;",
     "extern AudioBootStrap DISKAUDIO_bootstrap;\nextern AudioBootStrap ZANDEXAUDIO_bootstrap;")
edit("src/audio/SDL_audio.c", "static const AudioBootStrap *const bootstrap[] = {\n",
     "static const AudioBootStrap *const bootstrap[] = {\n#ifdef __INSTANTOS__\n    &ZANDEXAUDIO_bootstrap,\n#endif\n")
# Mesa here has no libGL of its own: desktop GL is EGL's, its functions from
# eglGetProcAddress. libGL.so.1 is LWJGL's shim when it is loaded, else
# libGLESv2 is the library SDL keeps open.
edit("src/video/SDL_egl.c", '#else\n// Desktop Linux/Unix-like\n#define DEFAULT_OGL        "libGL.so.1"',
     '#elif defined(__INSTANTOS__)\n#define DEFAULT_OGL        "libGL.so.1"\n#define ALT_OGL            "libGLESv2.so.2"\n'
     '#define DEFAULT_EGL        "libEGL.so.1"\n#define DEFAULT_OGL_ES2    "libGLESv2.so.2"\n'
     '#define DEFAULT_OGL_ES_PVR "libGLESv2.so.2"\n#define DEFAULT_OGL_ES     "libGLESv2.so.2"\n'
     '#else\n// Desktop Linux/Unix-like\n#define DEFAULT_OGL        "libGL.so.1"')
edit("CMakeLists.txt", "elseif(UNIX AND NOT APPLE AND NOT RISCOS AND NOT HAIKU)\n",
     "elseif(UNIX AND NOT APPLE AND NOT RISCOS AND NOT HAIKU)\n"
     "  sdl_glob_sources(\"${SDL3_SOURCE_DIR}/src/video/zandex/*.c\" \"${SDL3_SOURCE_DIR}/src/audio/zandex/*.c\")\n")
PY

stage="$WORK_DIR/stage"
rm -rf "$WORK_DIR/build" "$stage"
cmake -S "$src" -B "$WORK_DIR/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$ROOT/tools/ladybird-port/toolchain.cmake" -DCMAKE_INSTALL_PREFIX=/usr \
  -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF \
  -DSDL_X11=OFF -DSDL_WAYLAND=OFF -DSDL_KMSDRM=OFF -DSDL_RPI=OFF -DSDL_ROCKCHIP=OFF -DSDL_VIVANTE=OFF \
  -DSDL_OPENVR=OFF -DSDL_OPENGL=ON -DSDL_OPENGLES=ON -DSDL_VULKAN=ON -DSDL_RENDER_VULKAN=OFF -DSDL_RENDER_GPU=OFF \
  -DSDL_ALSA=OFF -DSDL_PULSEAUDIO=OFF -DSDL_PIPEWIRE=OFF -DSDL_JACK=OFF -DSDL_SNDIO=OFF -DSDL_OSS=OFF \
  -DSDL_DBUS=OFF -DSDL_IBUS=OFF -DSDL_LIBURING=OFF -DSDL_LIBUDEV=OFF -DSDL_HIDAPI=OFF -DSDL_HIDAPI_LIBUSB=OFF \
  -DSDL_FRIBIDI=OFF -DSDL_LIBTHAI=OFF -DSDL_SYSTEM_ICONV=OFF -DSDL_LIBICONV=OFF -DSDL_RPATH=OFF \
  -DSDL_DLOPEN_NOTES=OFF -DSDL_DISKAUDIO=ON -DSDL_DUMMYAUDIO=ON -DSDL_DUMMYVIDEO=ON -DSDL_OFFSCREEN=ON \
  -DSDL_DUMMYCAMERA=OFF -DSDL_UNIX_CONSOLE_BUILD=ON > "$WORK_DIR/configure.log"
grep -q "SDL_VIDEO_OPENGL_EGL 1" "$WORK_DIR/build/include-config-release/build_config/SDL_build_config.h" 2>/dev/null ||
  grep -rq "define SDL_VIDEO_OPENGL_EGL 1" "$WORK_DIR/build" --include=SDL_build_config.h ||
  { echo "SDL3 configured without EGL (see $WORK_DIR/configure.log)" >&2; exit 1; }
cmake --build "$WORK_DIR/build" -j"$JOBS"
DESTDIR="$stage" cmake --install "$WORK_DIR/build" > /dev/null

# Into the sysroot (later ports link it), the prefix made the sysroot's own.
rm -rf "$MLIBC_ROOT/include/SDL3"; cp -a "$stage/usr/include/SDL3" "$MLIBC_ROOT/include/"
cp -a "$stage/usr/lib/"libSDL3.so* "$MLIBC_ROOT/lib/"
mkdir -p "$MLIBC_ROOT/lib/pkgconfig" "$MLIBC_ROOT/lib/cmake"
sed "s|^prefix=.*|prefix=$MLIBC_ROOT|" "$stage/usr/lib/pkgconfig/sdl3.pc" > "$MLIBC_ROOT/lib/pkgconfig/sdl3.pc"
rm -rf "$MLIBC_ROOT/lib/cmake/SDL3"; cp -a "$stage/usr/lib/cmake/SDL3" "$MLIBC_ROOT/lib/cmake/"

# For LWJGL (it loads libSDL3.so by that name).
mkdir -p "$LWJGL_OUT"
llvm-strip --strip-unneeded -o "$LWJGL_OUT/libSDL3.so" "$(readlink -f "$stage/usr/lib/libSDL3.so")"

out="$BUILD_DIR/sdl3"
files="$out/item/files"
rm -rf "$out/item"; mkdir -p "$files/lib" "$files/include"
cp -a "$stage/usr/lib/"libSDL3.so* "$files/lib/"
cp -a "$stage/usr/lib/pkgconfig" "$stage/usr/lib/cmake" "$files/lib/"
cp -a "$stage/usr/include/SDL3" "$files/include/"
find "$files" -type d -exec chmod 755 {} +; find "$files" -type f -exec chmod 644 {} +
llvm-strip --strip-unneeded "$files/lib/"libSDL3.so.0.* 2>/dev/null || true
cat > "$out/item/meta" <<EOF
kind=package
name=SDL3
version=$version-${ITEM_REV:-2}
summary=Simple DirectMedia Layer 3: windows, input and sound for games
description=SDL $version gives games and media programs a window, the keyboard, mouse and sound in one portable library. On Zandex its windows are compositor windows, relative mouse mode is the compositor's pointer lock and its sound goes through the system mixer. OpenGL and OpenGL ES come from the system's Mesa, Vulkan surfaces from the system's Vulkan loader.
category=Developer tools
publisher=libsdl.org
license=zlib
icon=cube
tone=blue
EOF

"$CC" -O2 -I"$MLIBC_ROOT/include" "$PORT/sdl3_check.c" -L"$MLIBC_ROOT/lib" -lSDL3 -o "$out/sdl3-check"
printf 'SDL3 %s: %s (%s), %s/libSDL3.so, sdl3-check in %s\n' "$version" "$out/item" "$(du -sh "$files" | cut -f1)" \
  "$LWJGL_OUT" "$out"
