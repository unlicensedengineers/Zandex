#!/usr/bin/env bash
# SDL2 for Zandex: SDL 2.32.10 cross-built against mlibc with drivers of its
# own (tools/sdl-port: video through compositor windows, sound through
# audio-manager; OpenGL and OpenGL ES through Mesa's EGL, Vulkan surfaces
# as VK_INSTANTOS_surface through the system's loader), installed into the sysroot for later ports and
# as the Store item `sdl2` (build/sdl2/item: libSDL2, headers, sdl2-config,
# pkg-config file), plus build/sdl2/sdl-check (tools/run-sdl-check.sh).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
export MLIBC_ROOT="${MLIBC_ROOT:-$BUILD_DIR/mlibc-root}"
WORK_DIR="${WORK_DIR:-$HOME/sdl-port}"
PORT="$ROOT/tools/sdl-port"
CC="$ROOT/tools/ladybird-port/instantos-cc"
JOBS="${JOBS:-$(nproc)}"
export PATH="/usr/lib/llvm-20/bin:$PATH"

SDL_VERSION=2.32.10
SDL_SHA256=5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165

for f in lib/crt1.o lib/libc.so include/instantos/window.h include/instantos/audio.h; do
  [ -f "$MLIBC_ROOT/$f" ] || { printf '%s missing from the sysroot; run tools/build-mlibc.sh\n' "$f" >&2; exit 2; }
done
# Mesa's headers (tools/build-mesa.sh) for SDL's EGL/GL/GLES checks; SDL loads
# the libraries at run time, so only the headers are needed here.
MESA_INCLUDE="${MESA_INCLUDE:-$BUILD_DIR/mesa-root/usr/include}"
for d in EGL KHR GL GLES2 GLES3; do
  [ -d "$MESA_INCLUDE/$d" ] || { printf '%s/%s missing; run tools/build-mesa.sh (or set MESA_INCLUDE)\n' "$MESA_INCLUDE" "$d" >&2; exit 2; }
  rm -rf "$MLIBC_ROOT/include/$d"; cp -a "$MESA_INCLUDE/$d" "$MLIBC_ROOT/include/"
done

mkdir -p "$WORK_DIR"
tarball="$WORK_DIR/SDL2-$SDL_VERSION.tar.gz"
[ -s "$tarball" ] || curl -fsSL "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VERSION/SDL2-$SDL_VERSION.tar.gz" -o "$tarball"
echo "$SDL_SHA256  $tarball" | sha256sum -c --quiet - || { echo "SDL2 tarball does not have the pinned checksum" >&2; exit 1; }
src="$WORK_DIR/SDL2-$SDL_VERSION"
rm -rf "$src"; tar -C "$WORK_DIR" -xf "$tarball"

# The drivers, registered first for __INSTANTOS__ (instantos-cc defines it).
mkdir -p "$src/src/video/zandex" "$src/src/audio/zandex"
cp "$PORT/video/SDL_zandexvideo.c" "$PORT/video/SDL_zandexvulkan.c" "$src/src/video/zandex/"
cp "$PORT/audio/SDL_zandexaudio.c" "$src/src/audio/zandex/"
python3 - "$src" <<'PY'
import sys, pathlib
src = pathlib.Path(sys.argv[1])
def edit(rel, old, new, count=1):
    p = src / rel
    t = p.read_text()
    if old not in t:
        sys.exit("patch-sdl: %s: anchor not found: %r" % (rel, old))
    p.write_text(t.replace(old, new, count))
edit("src/video/SDL_sysvideo.h", "extern VideoBootStrap OFFSCREEN_bootstrap;",
     "extern VideoBootStrap OFFSCREEN_bootstrap;\nextern VideoBootStrap ZANDEX_bootstrap;")
edit("src/video/SDL_video.c", "static VideoBootStrap *bootstrap[] = {\n",
     "static VideoBootStrap *bootstrap[] = {\n#ifdef __INSTANTOS__\n    &ZANDEX_bootstrap,\n#endif\n")
edit("src/audio/SDL_sysaudio.h", "extern AudioBootStrap DISKAUDIO_bootstrap;",
     "extern AudioBootStrap DISKAUDIO_bootstrap;\nextern AudioBootStrap ZANDEXAUDIO_bootstrap;")
edit("src/audio/SDL_audio.c", "static const AudioBootStrap *const bootstrap[] = {\n",
     "static const AudioBootStrap *const bootstrap[] = {\n#ifdef __INSTANTOS__\n    &ZANDEXAUDIO_bootstrap,\n#endif\n")
# Mesa here has no libGL (it is GLX's): GL contexts are EGL's, their functions
# come from eglGetProcAddress, and libGLESv2 is the library SDL keeps open.
edit("src/video/SDL_egl.c", '#else\n/* Desktop Linux/Unix-like */\n#define DEFAULT_OGL        "libGL.so.1"',
     '#elif defined(__INSTANTOS__)\n#define DEFAULT_OGL        "libGLESv2.so.2"\n#define DEFAULT_EGL        "libEGL.so.1"\n'
     '#define DEFAULT_OGL_ES2    "libGLESv2.so.2"\n#define DEFAULT_OGL_ES_PVR "libGLESv2.so.2"\n'
     '#define DEFAULT_OGL_ES     "libGLESv2.so.2"\n'
     '#else\n/* Desktop Linux/Unix-like */\n#define DEFAULT_OGL        "libGL.so.1"')
edit("CMakeLists.txt", "if(UNIX OR APPLE)\n  # Relevant for Unix/Darwin only",
     "file(GLOB ZANDEX_SOURCES ${SDL2_SOURCE_DIR}/src/video/zandex/*.c ${SDL2_SOURCE_DIR}/src/audio/zandex/*.c)\n"
     "list(APPEND SOURCE_FILES ${ZANDEX_SOURCES})\n\n"
     "if(UNIX OR APPLE)\n  # Relevant for Unix/Darwin only")
PY

stage="$WORK_DIR/stage"
rm -rf "$WORK_DIR/build" "$stage"
cmake -S "$src" -B "$WORK_DIR/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$ROOT/tools/ladybird-port/toolchain.cmake" -DCMAKE_INSTALL_PREFIX=/usr \
  -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST=OFF -DSDL_TESTS=OFF \
  -DSDL_X11=OFF -DSDL_WAYLAND=OFF -DSDL_KMSDRM=OFF -DSDL_OPENGL=ON -DSDL_OPENGLES=ON -DSDL_VULKAN=ON -DSDL_RENDER_VULKAN=OFF \
  -DSDL_ALSA=OFF -DSDL_PULSEAUDIO=OFF -DSDL_PIPEWIRE=OFF -DSDL_JACK=OFF -DSDL_SNDIO=OFF -DSDL_OSS=OFF \
  -DSDL_ESD=OFF -DSDL_ARTS=OFF -DSDL_NAS=OFF -DSDL_LIBSAMPLERATE=OFF -DSDL_DBUS=OFF -DSDL_IBUS=OFF \
  -DSDL_FCITX=OFF -DSDL_LIBUDEV=OFF -DSDL_HIDAPI=OFF -DSDL_RPATH=OFF -DSDL_DISKAUDIO=ON -DSDL_DUMMYAUDIO=ON \
  -DSDL_OFFSCREEN=ON > "$WORK_DIR/configure.log"
cmake --build "$WORK_DIR/build" -j"$JOBS"
DESTDIR="$stage" cmake --install "$WORK_DIR/build" > /dev/null

# Into the sysroot (later ports link it), the prefix made the sysroot's own.
cp -a "$stage/usr/include/SDL2" "$MLIBC_ROOT/include/"
cp -a "$stage/usr/lib/"libSDL2* "$MLIBC_ROOT/lib/"
mkdir -p "$MLIBC_ROOT/lib/pkgconfig" "$MLIBC_ROOT/lib/cmake"
sed "s|^prefix=.*|prefix=$MLIBC_ROOT|" "$stage/usr/lib/pkgconfig/sdl2.pc" > "$MLIBC_ROOT/lib/pkgconfig/sdl2.pc"
rm -rf "$MLIBC_ROOT/lib/cmake/SDL2"; cp -a "$stage/usr/lib/cmake/SDL2" "$MLIBC_ROOT/lib/cmake/"

out="$BUILD_DIR/sdl2"
files="$out/item/files"
rm -rf "$out/item"; mkdir -p "$files/lib" "$files/include" "$files/bin"
cp -a "$stage/usr/lib/"libSDL2*.so* "$files/lib/"
cp -a "$stage/usr/lib/pkgconfig" "$stage/usr/lib/cmake" "$files/lib/"
cp -a "$stage/usr/include/SDL2" "$files/include/"
cp -a "$stage/usr/bin/sdl2-config" "$files/bin/"
find "$files" -type d -exec chmod 755 {} +; find "$files" -type f -exec chmod 644 {} +
chmod 755 "$files/bin/sdl2-config"
llvm-strip --strip-unneeded "$files/lib/"libSDL2-2.0.so.0.* 2>/dev/null || true
cat > "$out/item/meta" <<EOF
kind=package
name=SDL2
version=$SDL_VERSION-3
summary=Simple DirectMedia Layer: windows, input and sound for games
description=SDL $SDL_VERSION gives games and media programs a window, the keyboard, mouse and sound in one portable library. On Zandex its windows are compositor windows and its sound goes through the system mixer. OpenGL and OpenGL ES come from the system's Mesa: on the GPU where there is one, else drawn in software. Vulkan surfaces come from the system's Vulkan loader.
category=Developer tools
publisher=libsdl.org
license=zlib
icon=cube
tone=blue
EOF

"$CC" -O2 -I"$MLIBC_ROOT/include/SDL2" -D_REENTRANT "$PORT/sdl_check.c" -L"$MLIBC_ROOT/lib" -lSDL2 -lm \
  -o "$out/sdl-check"
printf 'SDL2 %s: %s (%s), sdl-check in %s\n' "$SDL_VERSION" "$out/item" "$(du -sh "$files" | cut -f1)" "$out"
"$CC" -O2 -I"$MLIBC_ROOT/include/SDL2" -D_REENTRANT "$PORT/sdl_gl_check.c" -L"$MLIBC_ROOT/lib" -lSDL2 \
  -o "$out/sdl-gl-check"
"$CC" -O2 -I"$MLIBC_ROOT/include/SDL2" -I"$src/src/video/khronos" -D_REENTRANT "$PORT/sdl_vk_check.c" \
  -L"$MLIBC_ROOT/lib" -lSDL2 -o "$out/sdl-vk-check"
