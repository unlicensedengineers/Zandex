#!/bin/bash
# Qt 6 for Zandex (plans/prism.md, tools/qt-port/README.md): qtbase built for
# the host (moc, rcc, uic ... which the cross build runs), then qtbase and the
# other modules cross-built for mlibc with the Ladybird port's compilers
# (tools/ladybird-port/toolchain.cmake) and the zandex platform plugin
# (tools/qt-port/qpa/zandex). Built on hippo.
#
# Installed for /usr (libraries in /usr/lib, plugins in /usr/lib/qt6/plugins,
# headers in /usr/include/qt6), staged in $QT_PORT/stage.
#
#   QT_PORT=~/qt-port   sources (src/), build trees, host Qt, the stage
#   ONLY="host qtbase qtsvg qtimageformats qtnetworkauth qt-check"
#   FORCE=1             reconfigure even if a build tree is there
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/.." && pwd)"
: "${QT_PORT:=$HOME/qt-port}"
: "${MLIBC_ROOT:=$tree/build/mlibc-root}"
export MLIBC_ROOT
QT_VERSION=6.12.1
ONLY="${ONLY:-host qtbase qtsvg qtimageformats qtnetworkauth qt-check}"
JOBS="${JOBS:-$(nproc)}"
src="$QT_PORT/src"
host="$QT_PORT/host"
stage="$QT_PORT/stage"
toolchain="$tree/tools/ladybird-port/toolchain.cmake"
# Mesa's EGL and GLES (tools/build-mesa.sh): Qt's OpenGL module (Prism needs it);
# the platform plugin makes no GL context yet, so programs fall back to raster.
mesa="$tree/build/mesa-root/lib/mlibc"
export PATH="/usr/lib/llvm-20/bin:$PATH"

declare -A SHA=(
  [qtbase]=cd837bb9fd631e20439a04eaa0c2f252f19ad92fdf5adf10229d0fbc2fab2d53
  [qtsvg]=6a7157a9a0556a129ae6582c7fbe57a0d6c0b83083cfcbd38d5d4a93b30c46e1
  [qtimageformats]=20a40732228cf0734c5b2335d4a816c1cab97dcdcc6d13073c0b1065e1c6c608
  [qtnetworkauth]=796fce05afe25a7100e74192567f90ac08f677a02abedbfd436b52efdaed7487
)

want() { [[ " $ONLY " == *" $1 "* ]]; }

fetch() {   # module -> its source directory
  local m="$1" dir="$src/$1-everywhere-src-$QT_VERSION"
  if [ ! -d "$dir" ]; then
    mkdir -p "$src"
    local tar="$src/$m-everywhere-src-$QT_VERSION.tar.xz"
    [ -f "$tar" ] || curl -fL -o "$tar" \
      "https://download.qt.io/official_releases/qt/${QT_VERSION%.*}/$QT_VERSION/submodules/$m-everywhere-src-$QT_VERSION.tar.xz"
    echo "${SHA[$m]}  $tar" | sha256sum -c - >&2
    tar -C "$src" -xf "$tar"
  fi
  echo "$dir"
}

if want host; then
  dir="$(fetch qtbase)"
  b="$QT_PORT/host-build"
  if [ ! -f "$b/build.ninja" ] || [ -n "${FORCE:-}" ]; then
    rm -rf "$b"
    cmake -S "$dir" -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$host" \
      -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF -DQT_BUILD_DOCS=OFF \
      -DINPUT_opengl=no -DFEATURE_opengl=OFF -DFEATURE_vulkan=OFF -DFEATURE_dbus=OFF \
      -DFEATURE_xcb=OFF -DFEATURE_wayland=OFF -DFEATURE_sql=OFF -DFEATURE_printsupport=OFF \
      -DFEATURE_testlib=ON
  fi
  cmake --build "$b" --parallel "$JOBS"
  cmake --install "$b"
fi

[ -x "$host/bin/qmake" ] || [ -x "$host/libexec/moc" ] || { echo "no host Qt in $host" >&2; exit 1; }

if want qtbase; then
  dir="$(fetch qtbase)"
  # The platform plugin goes in qtbase's tree.
  rm -rf "$dir/src/plugins/platforms/zandex"
  cp -r "$tree/tools/qt-port/qpa/zandex" "$dir/src/plugins/platforms/zandex"
  grep -q "add_subdirectory(zandex)" "$dir/src/plugins/platforms/CMakeLists.txt" ||
    printf '\nif(QT_FEATURE_freetype AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND INSTANTOS)\n    add_subdirectory(zandex)\nendif()\n' \
      >> "$dir/src/plugins/platforms/CMakeLists.txt"
  # Source fixes for mlibc (idempotent):
  # forkfd: no raw clone/waitid with pidfds; its generic SIGCHLD path.
  perl -0pi -e 's/#elif defined\(__linux__\)\n#  include "forkfd_linux.c"/#elif defined(__linux__) \&\& !defined(__INSTANTOS__)\n#  include "forkfd_linux.c"/' \
    "$dir/src/3rdparty/forkfd/forkfd.c"
  # No open64/stat64 and friends: off_t is 64 bits already.
  for f in "$dir/mkspecs/linux-clang/qplatformdefs.h" "$dir/mkspecs/linux-g++/qplatformdefs.h"; do
    perl -0pi -e 's/\n#define QT_USE_XOPEN_LFS_EXTENSIONS\n/\n#ifndef __INSTANTOS__\n#define QT_USE_XOPEN_LFS_EXTENSIONS\n#endif\n/' "$f"
  done
  grep -q "define statfs64 statfs" "$dir/src/corelib/io/qstorageinfo_linux.cpp" ||
    perl -0pi -e 's/\n(#include "qstorageinfo_linux_p.h"\n)/\n$1\n#ifdef __INSTANTOS__\n#define statfs64 statfs\n#endif\n/' \
      "$dir/src/corelib/io/qstorageinfo_linux.cpp"
  grep -q "define statfs64 statfs" "$dir/src/corelib/io/qstorageinfo_linux.cpp"
  # No perf events (testlib's benchmarks measure time).
  perl -pi -e 's/^#if defined\(Q_OS_LINUX\) && !defined\(QT_LINUXBASE\) && !defined\(Q_OS_ANDROID\) && !defined\(Q_OS_HARMONY\)$/$& && !defined(__INSTANTOS__)/' \
    "$dir/src/testlib/qbenchmark_p.h"
  # EGL helpers: no fbdev (linux/fb.h); the size comes from the screen.
  perl -pi -e 's/^#ifdef Q_OS_LINUX$/#if defined(Q_OS_LINUX) \&\& !defined(__INSTANTOS__)/; s/^#ifndef Q_OS_LINUX$/#if !defined(Q_OS_LINUX) || defined(__INSTANTOS__)/' \
    "$dir/src/gui/opengl/platform/egl/qeglconvenience.cpp"
  # Futexes through mlibc's syscall() (FUTEX_WAKE_OP too); no <asm/unistd.h>.
  perl -0pi -e 's/\n#include <asm\/unistd.h>\n/\n#ifndef __INSTANTOS__\n#include <asm\/unistd.h>\n#endif\n/' \
    "$dir/src/corelib/thread/qfutex_linux_p.h"
  b="$QT_PORT/build-qtbase"
  if [ ! -f "$b/build.ninja" ] || [ -n "${FORCE:-}" ]; then
    rm -rf "$b"
    cmake -S "$dir" -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_TOOLCHAIN_FILE="$toolchain" -DQT_HOST_PATH="$host" \
      -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_STAGING_PREFIX="$stage/usr" \
      -DINSTALL_INCLUDEDIR=include/qt6 -DINSTALL_ARCHDATADIR=lib/qt6 -DINSTALL_PLUGINSDIR=lib/qt6/plugins \
      -DINSTALL_LIBEXECDIR=lib/qt6/libexec -DINSTALL_MKSPECSDIR=lib/qt6/mkspecs -DINSTALL_DATADIR=share/qt6 \
      -DINSTALL_QMLDIR=lib/qt6/qml -DINSTALL_DESCRIPTIONSDIR=lib/qt6/modules -DINSTALL_TRANSLATIONSDIR=share/qt6/translations \
      -DINSTALL_DOCDIR=share/doc/qt6 -DINSTALL_EXAMPLESDIR=lib/qt6/examples -DINSTALL_TESTSDIR=lib/qt6/tests \
      -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF -DQT_BUILD_DOCS=OFF -DBUILD_SHARED_LIBS=ON \
      -DQT_QPA_PLATFORMS=zandex -DQT_QPA_DEFAULT_PLATFORM=zandex \
      -DINPUT_opengl=es2 -DFEATURE_opengles2=ON -DFEATURE_egl=ON -DFEATURE_vulkan=OFF \
      -DGLESv2_INCLUDE_DIR="$MLIBC_ROOT/include" -DGLESv2_LIBRARY="$mesa/libGLESv2.so" \
      -DEGL_INCLUDE_DIR="$MLIBC_ROOT/include" -DEGL_LIBRARY="$mesa/libEGL.so" \
      -DCMAKE_EXE_LINKER_FLAGS="-Wl,-rpath-link,$mesa" -DCMAKE_SHARED_LINKER_FLAGS="-Wl,-rpath-link,$mesa" \
      -DFEATURE_xcb=OFF -DFEATURE_xlib=OFF -DFEATURE_wayland=OFF -DFEATURE_linuxfb=OFF -DFEATURE_vnc=OFF \
      -DFEATURE_eglfs=OFF -DFEATURE_directfb=OFF -DFEATURE_vkkhrdisplay=OFF \
      -DFEATURE_libinput=OFF -DFEATURE_evdev=OFF -DFEATURE_tslib=OFF -DFEATURE_mtdev=OFF \
      -DFEATURE_xkbcommon=OFF -DFEATURE_libudev=OFF -DFEATURE_journald=OFF -DFEATURE_slog2=OFF \
      -DFEATURE_dbus=OFF -DFEATURE_glib=OFF -DFEATURE_icu=OFF -DFEATURE_fontconfig=OFF \
      -DFEATURE_sql=OFF -DFEATURE_printsupport=OFF -DFEATURE_testlib=ON \
      -DFEATURE_freetype=ON -DFEATURE_system_freetype=OFF -DFEATURE_harfbuzz=ON -DFEATURE_system_harfbuzz=OFF \
      -DFEATURE_system_pcre2=OFF -DFEATURE_system_png=OFF -DFEATURE_system_jpeg=OFF \
      -DFEATURE_system_doubleconversion=OFF -DFEATURE_system_zlib=ON -DFEATURE_system_libb2=OFF \
      -DFEATURE_openssl=ON -DFEATURE_openssl_linked=ON -DFEATURE_ssl=ON -DFEATURE_brotli=OFF -DFEATURE_zstd=OFF \
      -DFEATURE_reduce_relocations=OFF -DFEATURE_gtk3=OFF -DFEATURE_xcb_xlib=OFF \
      -DFEATURE_use_lld_linker=OFF -DFEATURE_use_gold_linker=OFF -DFEATURE_use_bfd_linker=OFF \
      -DFEATURE_backtrace=OFF -DFEATURE_libcpp_hardening=OFF \
      2>&1 | tee "$QT_PORT/qtbase-configure.log"
    [ -f "$b/build.ninja" ]
  fi
  cmake --build "$b" --parallel "$JOBS"
  cmake --install "$b"
fi

qtcmake="$stage/usr/bin/qt-cmake"
# Everything built on this Qt finds Mesa's EGL and GLES (outside the sysroot) as
# qtbase did; QtGui depends on them.
gl_args=(-DGLESv2_INCLUDE_DIR="$MLIBC_ROOT/include" -DGLESv2_LIBRARY="$mesa/libGLESv2.so"
  -DEGL_INCLUDE_DIR="$MLIBC_ROOT/include" -DEGL_LIBRARY="$mesa/libEGL.so"
  -DCMAKE_EXE_LINKER_FLAGS="-Wl,-rpath-link,$mesa -Wl,-rpath-link,$stage/usr/lib"
  -DCMAKE_SHARED_LINKER_FLAGS="-Wl,-rpath-link,$mesa -Wl,-rpath-link,$stage/usr/lib"
  -DCMAKE_MODULE_LINKER_FLAGS="-Wl,-rpath-link,$mesa -Wl,-rpath-link,$stage/usr/lib")
module() {   # qtsvg, qtimageformats, qtnetworkauth: on the staged qtbase
  local m="$1" dir b
  dir="$(fetch "$m")"
  b="$QT_PORT/build-$m"
  if [ ! -f "$b/build.ninja" ] || [ -n "${FORCE:-}" ]; then
    rm -rf "$b"
    "$qtcmake" -S "$dir" -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=Release -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF "${gl_args[@]}" \
      "${@:2}" 2>&1 | tee "$QT_PORT/$m-configure.log"
    [ -f "$b/build.ninja" ]
  fi
  cmake --build "$b" --parallel "$JOBS"
  cmake --install "$b"
}
want qtsvg && module qtsvg
want qtimageformats && module qtimageformats -DFEATURE_jasper=OFF -DFEATURE_mng=OFF -DFEATURE_tiff=OFF \
  -DFEATURE_system_webp=OFF
want qtnetworkauth && module qtnetworkauth

if want qt-check; then
  b="$QT_PORT/build-qt-check"
  rm -rf "$b"
  "$qtcmake" -S "$tree/tools/qt-port/qt-check" -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=Release "${gl_args[@]}"
  cmake --build "$b" --parallel "$JOBS"
  cp "$b/qt-check" "$QT_PORT/qt-check"
fi
echo "build-qt: done ($ONLY)"
