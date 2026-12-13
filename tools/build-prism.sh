#!/bin/bash
# Prism Launcher 12 for Zandex (plans/prism.md step 3), on hippo: its
# dependencies cross-built static into $PRISM_PORT/deps (cmark, toml++,
# libarchive, libqrencode; zlib, bzip2 and xz from the sysroot), ECM for the
# host, then Prism against the Qt of tools/build-qt.sh, for /usr (staged in
# $PRISM_PORT/stage). Sources are git tags, checked against the commits below.
#
#   PRISM_PORT=~/prism-port  QT_PORT=~/qt-port
#   ONLY="deps prism"        FORCE=1 reconfigures
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/.." && pwd)"
: "${PRISM_PORT:=$HOME/prism-port}"
: "${QT_PORT:=$HOME/qt-port}"
: "${MLIBC_ROOT:=$tree/build/mlibc-root}"
export MLIBC_ROOT
ONLY="${ONLY:-deps prism}"
JOBS="${JOBS:-$(nproc)}"
src="$PRISM_PORT/src"
deps="$PRISM_PORT/deps"
toolchain="$tree/tools/ladybird-port/toolchain.cmake"
mesa="$tree/build/mesa-root/lib/mlibc"
qtstage="$QT_PORT/stage/usr"
export PATH="/usr/lib/llvm-20/bin:$PATH"

want() { [[ " $ONLY " == *" $1 "* ]]; }

# name url tag commit
checkout() {
  local name="$1" url="$2" tag="$3" commit="$4" dir="$src/$1"
  if [ ! -d "$dir/.git" ]; then
    mkdir -p "$src"
    git clone -q --depth 1 --branch "$tag" "$url" "$dir"
  fi
  local have
  have="$(git -C "$dir" rev-parse HEAD)"
  [ "$have" = "$commit" ] || { echo "$name: $have is not $commit" >&2; exit 1; }
  echo "$dir"
}

cross() {   # name source-dir cmake-args...: static, into $deps
  local name="$1" dir="$2" b="$PRISM_PORT/build-$1"
  shift 2
  if [ ! -f "$b/build.ninja" ] || [ -n "${FORCE:-}" ]; then
    rm -rf "$b"
    cmake -S "$dir" -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$toolchain" \
      -DCMAKE_INSTALL_PREFIX="$deps" -DCMAKE_PREFIX_PATH="$deps" -DCMAKE_FIND_ROOT_PATH="$deps" \
      -DBUILD_SHARED_LIBS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON "$@"
  fi
  cmake --build "$b" --parallel "$JOBS"
  cmake --install "$b"
}

if want deps; then
  ecm="$(checkout ecm https://invent.kde.org/frameworks/extra-cmake-modules.git v6.9.0 \
    44700a805ad41302a81eebd1fe885b9ca18bf7c8)"
  cmake -S "$ecm" -B "$PRISM_PORT/build-ecm" -DCMAKE_INSTALL_PREFIX="$PRISM_PORT/host" -DBUILD_TESTING=OFF \
    -DBUILD_HTML_DOCS=OFF -DBUILD_MAN_DOCS=OFF -DBUILD_QTHELP_DOCS=OFF > /dev/null
  cmake --install "$PRISM_PORT/build-ecm" > /dev/null

  d="$(checkout cmark https://github.com/commonmark/cmark.git 0.31.1 bb3678d7a73cb02d35c8876ecd097072636200a8)"
  cross cmark "$d" -DBUILD_TESTING=OFF -DCMARK_SHARED=OFF -DCMARK_STATIC=ON
  d="$(checkout tomlplusplus https://github.com/marzer/tomlplusplus.git v3.4.0 30172438cee64926dc41fdd9c11fb3ba5b2ba9de)"
  cross tomlplusplus "$d"
  d="$(checkout libqrencode https://github.com/fukuchi/libqrencode.git v4.1.1 715e29fd4cd71b6e452ae0f4e36d917b43122ce8)"
  cross libqrencode "$d" -DWITH_TOOLS=OFF -DWITH_TESTS=OFF
  d="$(checkout libarchive https://github.com/libarchive/libarchive.git v3.8.1 9525f90ca4bd14c7b335e2f8c84a4607b0af6bdf)"
  cross libarchive "$d" -DENABLE_TEST=OFF -DENABLE_TAR=OFF -DENABLE_CPIO=OFF -DENABLE_CAT=OFF -DENABLE_UNZIP=OFF \
    -DENABLE_OPENSSL=OFF -DENABLE_LIBB2=OFF -DENABLE_LZ4=OFF -DENABLE_ZSTD=OFF -DENABLE_LIBXML2=OFF \
    -DENABLE_EXPAT=OFF -DENABLE_PCREPOSIX=OFF -DENABLE_PCRE2POSIX=OFF -DENABLE_ICONV=OFF -DENABLE_ACL=OFF \
    -DENABLE_XATTR=OFF -DENABLE_CNG=OFF -DENABLE_MBEDTLS=OFF -DENABLE_NETTLE=OFF -DENABLE_LZO=OFF \
    -DENABLE_ZLIB=ON -DENABLE_BZip2=OFF -DENABLE_LZMA=OFF -DBUILD_SHARED_LIBS=OFF
fi

if want prism; then
  d="$(checkout prism https://github.com/PrismLauncher/PrismLauncher.git 12.0.0 9e44e925e7c8b16e2935de3e6878483afef8b032)"
  if [ ! -f "$d/libraries/libnbtplusplus/CMakeLists.txt" ]; then
    git -C "$d" submodule update --init --depth 1 libraries/libnbtplusplus
  fi
  [ "$(git -C "$d/libraries/libnbtplusplus" rev-parse HEAD)" = 3538933614059f0f44388a2b16f3db25ce42285b ]
  [ -f "$tree/tools/prism-port/patch-prism.py" ] && python3 "$tree/tools/prism-port/patch-prism.py" "$d"
  b="$PRISM_PORT/build-prism"
  if [ ! -f "$b/build.ninja" ] || [ -n "${FORCE:-}" ]; then
    rm -rf "$b"
    # No Java downloader (-DLauncher_ENABLE_JAVA_DOWNLOADER=OFF): the runtimes it
    # fetches are glibc builds; the Store's jdk21/jdk25 are found by the scan.
    # pkg-config for libqrencode, libarchive and toml++ (Prism looks there),
    # only in our prefix.
    PKG_CONFIG_LIBDIR="$deps/lib/pkgconfig:$deps/share/pkgconfig:$MLIBC_ROOT/lib/pkgconfig" \
    PKG_CONFIG_SYSROOT_DIR="" \
    "$qtstage/bin/qt-cmake" -S "$d" -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_STAGING_PREFIX="$PRISM_PORT/stage/usr" \
      -DCMAKE_PREFIX_PATH="$deps;$PRISM_PORT/host" -DCMAKE_FIND_ROOT_PATH="$deps;$qtstage;$PRISM_PORT/host" \
      -DECM_DIR="$PRISM_PORT/host/share/ECM/cmake" \
      -DLauncher_QT_VERSION_MAJOR=6 -DBUILD_TESTING=OFF \
      -DLauncher_ENABLE_GAMEMODE=OFF -DLauncher_BUILD_PLATFORM=Zandex \
      -DLauncher_ENABLE_JAVA_DOWNLOADER=OFF \
      -DGLESv2_INCLUDE_DIR="$MLIBC_ROOT/include" -DGLESv2_LIBRARY="$mesa/libGLESv2.so" \
      -DEGL_INCLUDE_DIR="$MLIBC_ROOT/include" -DEGL_LIBRARY="$mesa/libEGL.so" \
      -DCMAKE_EXE_LINKER_FLAGS="-Wl,-rpath-link,$mesa -Wl,-rpath-link,$qtstage/lib" \
      -DCMAKE_SHARED_LINKER_FLAGS="-Wl,-rpath-link,$mesa -Wl,-rpath-link,$qtstage/lib" \
      -DCMAKE_MODULE_LINKER_FLAGS="-Wl,-rpath-link,$mesa -Wl,-rpath-link,$qtstage/lib" \
      2>&1 | tee "$PRISM_PORT/prism-configure.log"
    [ -f "$b/build.ninja" ]
  fi
  cmake --build "$b" --parallel "$JOBS"
  cmake --install "$b"
fi
echo "build-prism: done ($ONLY)"
