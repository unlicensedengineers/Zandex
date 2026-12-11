#!/usr/bin/env bash
# The third-party libraries LWJGL loads by name (plans/java.md step 2), built
# on hippo for Zandex from LWJGL's own forks (github.com/LWJGL-CI) with the
# options of their CI (.github/workflows/lwjgl.yml), through the Ladybird
# port's instantos-cc and toolchain.cmake:
#   libjemalloc.so     jemalloc, symbols prefixed je_ (lwjgl-jemalloc)
#   libfreetype.so     FreeType with HarfBuzz inside, no PNG (that is zlib, which
#                      Zandex has no shared library of; only colour bitmap glyphs)
#   libshaderc.so      shaderc with glslang and SPIRV-Tools (lwjgl-shaderc, 3.4.x)
#   libspirv-cross.so  SPIRV-Cross's C API (lwjgl-spvc, 3.4.x)
#   libglfw.so         GLFW 3.4 with a Zandex platform (tools/glfw-port)
#   libopenal.so       OpenAL Soft with an audio-manager backend (tools/openal-port)
# libSDL3.so comes from tools/build-sdl3.sh.
# C++ ones use the shared libc++ (the libcxx Store item).
#
#   tools/build-lwjgl-deps.sh [jemalloc freetype shaderc spvc glfw openal]  -> ~/lwjgl-port/out/deps
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${WORK:-$HOME/lwjgl-port}"
DEPS="$WORK/deps"
OUT="$WORK/out/deps"
T="$ROOT/tools/ladybird-port"
JOBS="${JOBS:-6}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
[ -f "$ROOT/build/mlibc-root/lib/libc.so" ] || { echo "mlibc is not built (tools/build-mlibc.sh)" >&2; exit 2; }
mkdir -p "$DEPS" "$OUT"
CMAKE=(cmake -G Ninja -DCMAKE_TOOLCHAIN_FILE="$T/toolchain.cmake" -DCMAKE_BUILD_TYPE=Release)

fork() {   # fork REPO DIR: LWJGL-CI's fork at its default branch
  [ -d "$DEPS/$2" ] || git clone -q --depth 1 "https://github.com/LWJGL-CI/$1.git" "$DEPS/$2"
}

build_jemalloc() {
  fork jemalloc jemalloc
  cd "$DEPS/jemalloc"
  [ -f configure ] || ./autogen.sh --version >/dev/null 2>&1 || autoconf
  mkdir -p build && cd build
  if [ ! -f Makefile ]; then
    CC="$T/instantos-cc" CXX="$T/instantos-c++" CFLAGS="-O2" ../configure -q --host=x86_64-unknown-linux-musl \
      --with-jemalloc-prefix=je_ --disable-stats --disable-fill --disable-cxx --enable-doc=no \
      --disable-initial-exec-tls
  fi
  make -s -j"$JOBS" build_lib_shared
  llvm-strip -o "$OUT/libjemalloc.so" lib/libjemalloc.so.2
}

build_freetype() {
  fork freetype freetype
  cd "$DEPS/freetype"
  cat > "$DEPS/meson-cross.ini" <<EOF
[binaries]
c = '$T/instantos-cc'
cpp = '$T/instantos-c++'
ar = 'llvm-ar'
strip = 'llvm-strip'
pkg-config = 'false'

[host_machine]
system = 'linux'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'
EOF
  [ -d build ] || meson setup build --cross-file "$DEPS/meson-cross.ini" --wrap-mode=default \
    --force-fallback-for=harfbuzz -Dbrotli=disabled -Dbzip2=disabled -Dharfbuzz=enabled \
    -Dpng=disabled -Dzlib=internal -Dtests=disabled -Dbuildtype=release -Dfreetype2:zlib=disabled \
    -Dfreetype2:png=disabled -Dharfbuzz:experimental_api=true -Dharfbuzz:subset=disabled \
    -Dharfbuzz:raster=disabled -Dharfbuzz:vector=disabled -Db_ndebug=true -Derror_strings=true \
    -Ddefault_library=shared
  meson compile -C build
  llvm-strip -o "$OUT/libfreetype.so" build/libfreetype.so
}

build_shaderc() {
  fork shaderc shaderc
  cd "$DEPS/shaderc"
  [ -d third_party/glslang ] || python3 utils/git-sync-deps
  [ -f build/build.ninja ] || "${CMAKE[@]}" -B build -DSHADERC_SKIP_INSTALL=ON -DSHADERC_SKIP_TESTS=ON \
    -DSHADERC_SKIP_EXAMPLES=ON -DSPIRV_SKIP_EXECUTABLES=ON -DENABLE_GLSLANG_BINARIES=OFF
  cmake --build build --target shaderc_shared -j "$JOBS"
  llvm-strip -o "$OUT/libshaderc.so" build/libshaderc/libshaderc_shared.so
}

build_spvc() {
  fork SPIRV-Cross spirv-cross
  cd "$DEPS/spirv-cross"
  [ -f build/build.ninja ] || "${CMAKE[@]}" -B build -DSPIRV_CROSS_STATIC=OFF -DSPIRV_CROSS_SHARED=ON \
    -DSPIRV_CROSS_CLI=OFF -DSPIRV_CROSS_ENABLE_TESTS=OFF -DSPIRV_CROSS_SKIP_INSTALL=ON \
    -DSPIRV_CROSS_WERROR=OFF -DSPIRV_CROSS_FORCE_PIC=ON
  cmake --build build -j "$JOBS"
  llvm-strip -o "$OUT/libspirv-cross.so" build/libspirv-cross-c-shared.so
}

build_glfw() {
  fork glfw glfw
  cd "$DEPS/glfw"
  python3 "$ROOT/tools/glfw-port/patch-glfw.py" .
  [ -f build/build.ninja ] || "${CMAKE[@]}" -B build -DBUILD_SHARED_LIBS=ON -DGLFW_BUILD_ZANDEX=ON \
    -DGLFW_BUILD_X11=OFF -DGLFW_BUILD_WAYLAND=OFF -DGLFW_BUILD_EXAMPLES=OFF -DGLFW_BUILD_TESTS=OFF \
    -DGLFW_BUILD_DOCS=OFF -DGLFW_INSTALL=OFF
  cmake --build build -j "$JOBS"
  llvm-strip -o "$OUT/libglfw.so" build/src/libglfw.so.3
}

# OpenAL Soft (plans/java.md step 4) with a Zandex backend of its own
# (tools/openal-port: playback through audio-manager), every other backend off.
build_openal() {
  fork openal-soft openal
  cd "$DEPS/openal"
  cp "$ROOT/tools/openal-port/zandex.cpp" "$ROOT/tools/openal-port/zandex.h" alc/backends/
  python3 - <<'PY'
import pathlib, sys
def edit(rel, old, new):
    p = pathlib.Path(rel)
    t = p.read_text()
    if new in t:
        return
    if old not in t:
        sys.exit("patch-openal: %s: anchor not found: %r" % (rel, old))
    p.write_text(t.replace(old, new, 1))
edit("alc/alc.cpp", "#if HAVE_OSS\n#include \"backends/oss.h\"\n#endif\n",
     "#if HAVE_OSS\n#include \"backends/oss.h\"\n#endif\n#ifdef __INSTANTOS__\n#include \"backends/zandex.h\"\n#endif\n")
edit("alc/alc.cpp", "std::array BackendList{\n",
     "std::array BackendList{\n#ifdef __INSTANTOS__\n    BackendInfo{\"zandex\"sv, ZandexBackendFactory::getFactory},\n#endif\n")
edit("CMakeLists.txt", "    alc/backends/null.cpp\n)",
     "    alc/backends/null.cpp\n    alc/backends/zandex.cpp\n)")
PY
  [ -f build/build.ninja ] || "${CMAKE[@]}" -B build -DALSOFT_UTILS=OFF -DALSOFT_EXAMPLES=OFF -DALSOFT_TESTS=OFF \
    -DALSOFT_INSTALL=OFF -DALSOFT_RTKIT=OFF -DALSOFT_ENABLE_MODULES=OFF -DCMAKE_CXX_SCAN_FOR_MODULES=OFF -DALSOFT_DLOPEN=OFF \
    -DALSOFT_DLOPEN_NOTES=OFF -DALSOFT_UPDATE_BUILD_VERSION=OFF -DALSOFT_EMBED_HRTF_DATA=ON \
    -DALSOFT_BACKEND_PIPEWIRE=OFF -DALSOFT_BACKEND_PULSEAUDIO=OFF -DALSOFT_BACKEND_ALSA=OFF \
    -DALSOFT_BACKEND_OSS=OFF -DALSOFT_BACKEND_SOLARIS=OFF -DALSOFT_BACKEND_SNDIO=OFF \
    -DALSOFT_BACKEND_JACK=OFF -DALSOFT_BACKEND_PORTAUDIO=OFF -DALSOFT_BACKEND_SDL2=OFF \
    -DALSOFT_BACKEND_SDL3=OFF -DALSOFT_BACKEND_WAVE=ON
  cmake --build build -j "$JOBS"
  llvm-strip -o "$OUT/libopenal.so" "$(readlink -f build/libopenal.so)"
}

for dep in ${@:-jemalloc freetype shaderc spvc glfw openal}; do
  echo "== $dep"
  ( "build_$dep" )
done
ls -la "$OUT"
