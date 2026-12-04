#!/bin/bash
# Configures and builds Ladybird for InstantOS (after the dependencies:
# tools/ladybird-port/build-deps.sh).
#
#   build-ladybird.sh [TARGET...]     default: js
#
#   PORT     the work directory (src, vcpkg, installed, build); ~/ladybird
#   GUI      1: with the GUI targets (LibWeb, the services)
#   JOBS     parallel compiles
#   VULKAN   1 (default): Skia paints through Vulkan where there is a GPU
#            (HAS_VULKAN; build-deps.sh installs the loader, headers, VMA and Skia's
#            Vulkan backend); 0: CMake does not find Vulkan, HAS_VULKAN off
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../.." && pwd)"
: "${PORT:=$HOME/ladybird}" "${GUI:=0}" "${JOBS:=$(nproc)}"
export MLIBC_ROOT="${MLIBC_ROOT:-$tree/build/mlibc-root}"
export PATH="/opt/tools/bin:/usr/lib/llvm-20/bin:$HOME/.cargo/bin:$PATH"
export VCPKG_ROOT="$PORT/vcpkg" VCPKG_DISABLE_METRICS=1
out="$PORT/build$([ "$GUI" = 1 ] && echo -gui || true)"

ln -sf instantos-cc "$here/instantos-c++"
chmod +x "$here/instantos-cc" "$here/instantos-cargo"
# What Rust code calls through renamed symbols (instantos-cargo).
"$here/instantos-cc" -O2 -fvisibility=hidden -DRUST_COMPAT_DIRECT -c "$tree/tools/rust-port/compat.c" -o "$PORT/rust-compat.o"
rm -f "$MLIBC_ROOT/lib/librust-compat.a"
llvm-ar rcs "$MLIBC_ROOT/lib/librust-compat.a" "$PORT/rust-compat.o"

python3 "$here/patch-ladybird.py" "$PORT/src"
# The front end (ui/), copied only where it changed.
mkdir -p "$PORT/src/UI/InstantOS"
for f in "$here"/ui/*; do
  cmp -s "$f" "$PORT/src/UI/InstantOS/${f##*/}" || cp "$f" "$PORT/src/UI/InstantOS/"
done
# The AudioServer's InstantOS backend (audioserver/), the same way.
for f in "$here"/audioserver/*; do
  cmp -s "$f" "$PORT/src/Services/AudioServer/${f##*/}" || cp "$f" "$PORT/src/Services/AudioServer/"
done
# It talks to audio-manager through <instantos/audio.h> (tools/build-mlibc.sh installs
# it); a sysroot from before that gets it here.
cmp -s "$tree/outside/iUserApps/outside/ilibcxx/include/instantos/audio.h" "$MLIBC_ROOT/include/instantos/audio.h" ||
  install -D -m 644 "$tree/outside/iUserApps/outside/ilibcxx/include/instantos/audio.h" "$MLIBC_ROOT/include/instantos/audio.h"
# The front end copies and pastes through the system clipboard.
cmp -s "$tree/outside/iUserApps/outside/ilibcxx/include/instantos/clipboard.h" "$MLIBC_ROOT/include/instantos/clipboard.h" ||
  install -D -m 644 "$tree/outside/iUserApps/outside/ilibcxx/include/instantos/clipboard.h" "$MLIBC_ROOT/include/instantos/clipboard.h"
bash "$here/make-ui-include.sh" "$PORT/ui-include"

# Its dma-buf images (USE_VULKAN_DMABUF_IMAGES: video decoded through Vulkan,
# plans/video-decode.md) need libdrm's drm_fourcc.h, found by pkg-config: a prefix
# of libdrm's headers alone (tools/build-libdrm.sh puts libdrm in the sysroot),
# since the sysroot's include directory as a -I would come before vcpkg's headers
# (Mesa's older Vulkan ones among them).
if [ -f "$MLIBC_ROOT/lib/pkgconfig/libdrm.pc" ]; then
  drm="$PORT/libdrm"
  mkdir -p "$drm/include/libdrm" "$drm/lib/pkgconfig"
  cp -u "$MLIBC_ROOT"/include/libdrm/*.h "$drm/include/libdrm/"
  cp -u "$MLIBC_ROOT"/include/xf86drm*.h "$drm/include/"
  version="$(sed -n 's/^Version: //p' "$MLIBC_ROOT/lib/pkgconfig/libdrm.pc")"
  cat > "$drm/lib/pkgconfig/libdrm.pc" <<PC
prefix=$drm
includedir=\${prefix}/include

Name: libdrm
Description: libdrm headers
Version: $version
Libs:
Cflags: -I\${includedir} -I\${includedir}/libdrm
PC
  export PKG_CONFIG_PATH="$drm/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
else
  echo "build-ladybird.sh: no libdrm in $MLIBC_ROOT (tools/build-libdrm.sh): no video through Vulkan" >&2
fi

# Ladybird turns Vulkan on by itself when it finds the packages.
hide_vulkan="$([ "${VULKAN:-1}" = 1 ] && echo OFF || echo ON)"
cache_opts=(-DCMAKE_DISABLE_FIND_PACKAGE_Vulkan="$hide_vulkan" -DCMAKE_DISABLE_FIND_PACKAGE_VulkanHeaders="$hide_vulkan")
# CMake runs its ninja over the build log after configuring: it must be the one
# that builds (/opt/tools/bin's 1.13 writes log v7; the system's 1.11 rewrites it
# as v5, which 1.13 then throws away, and everything is built again).
cache_opts+=(-DCMAKE_MAKE_PROGRAM="$(command -v ninja)")
if [ ! -f "$out/build.ninja" ] || [ "${RECONFIGURE:-0}" = 1 ]; then
  cmake -S "$PORT/src" -B "$out" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
    -DVCPKG_CHAINLOAD_TOOLCHAIN_FILE="$here/toolchain.cmake" \
    -DVCPKG_TARGET_TRIPLET=x64-instantos -DVCPKG_HOST_TRIPLET=x64-linux-release \
    -DVCPKG_OVERLAY_TRIPLETS="$here/triplets" \
    -DVCPKG_MANIFEST_MODE=OFF -DVCPKG_INSTALLED_DIR="$PORT/installed" \
    -DRUST_TARGET_TRIPLE=x86_64-unknown-linux-musl -DRUST_CARGO="$here/instantos-cargo" \
    -DLADYBIRD_BASELINE_CPU_TARGET=ON -DLADYBIRD_ENABLE_CPPTRACE=OFF -DLADYBIRD_ENABLE_CCACHE=OFF \
    -DLADYBIRD_ENABLE_UPDATE_CHECK=OFF -DENABLE_INSTALL_HEADERS=OFF -DENABLE_INSTALL_FREEDESKTOP_FILES=OFF \
    -DBUILD_TESTING="$([ "$GUI" = 1 ] && echo OFF || echo ON)"     -DINSTANTOS_ILIBCXX="$tree/outside/iUserApps/outside/ilibcxx" -DINSTANTOS_UI_INCLUDE="$PORT/ui-include"     -DLADYBIRD_CACHE_DIR="$PORT/caches" -DENABLE_GUI_TARGETS="$([ "$GUI" = 1 ] && echo ON || echo OFF)" \
    "${cache_opts[@]}" ${CMAKE_EXTRA:-}
elif ! grep -Eq "^CMAKE_DISABLE_FIND_PACKAGE_Vulkan:[A-Z]*=$hide_vulkan\$" "$out/CMakeCache.txt"; then
  # A build directory configured the other way (or from before the packages).
  cmake "${cache_opts[@]}" "$out" > /dev/null
fi
[ $# -gt 0 ] || set -- js
ninja -C "$out" -j "$JOBS" -k "${KEEP:-1}" "$@"
# A Rust library that still calls pthread_attr_init has musl's idea of its type
# (instantos-cargo did not get to it): programs would crash in a thread's start.
for lib in "$out"/cargo/build/x86_64-unknown-linux-musl/release/lib*.a; do
  [ -f "$lib" ] || continue
  if llvm-nm "$lib" 2>/dev/null | grep -E " U (pthread_attr_init|sigaction)$" > /dev/null; then
    echo "build-ladybird.sh: $lib was not redirected to tools/rust-port/compat.c" >&2
    exit 1
  fi
done
