#!/usr/bin/env bash
# Cross-build the Khronos Vulkan loader (libvulkan.so.1) for mlibc, then
# vk-probe (tools/mesa-tests/vk_probe.c), which goes through it to Mesa's anv.
#
# The version is the one Ladybird's vcpkg baseline pins (vulkan-loader and
# vulkan-headers 1.4.363.0, the same GitHub archives and checksums): hippo
# builds the same loader through vcpkg (tools/ladybird-port/build-deps.sh) for
# Ladybird's find_package(Vulkan), and this one is what InstantOS runs, from
# /lib/mlibc. The compiler is the Ladybird port's (tools/ladybird-port:
# toolchain.cmake, instantos-cc), so the two builds match; options as vcpkg's
# port (no X11/Wayland/DirectFB WSI, no tests).
#
# Where it looks for drivers: the loader's Linux defaults (prefix /usr, so
# SYSCONFDIR /etc). The kernel mounts the initrd's vulkan/ at /etc/vulkan,
# which holds Mesa's intel_icd.x86_64.json (-> /lib/mlibc/libvulkan_intel.so;
# CMakeLists.txt bundles it with Mesa).
#
# Out: build/vulkan-loader/libvulkan.so.1 (stripped) and vk-probe, which CMake
# bundles as /lib/mlibc/libvulkan.so.1 and /bin/vk-probe (rerun cmake). Trees
# in ~/vulkan-port (VULKAN_WORK). Needs tools/build-mlibc.sh first. The loader
# knows VK_INSTANTOS_surface (tools/vulkan-loader-port/patch-loader.py).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export MLIBC_ROOT="${MLIBC_ROOT:-$ROOT/build/mlibc-root}"
OUT="${VULKAN_OUT:-$ROOT/build/vulkan-loader}"
WORK="${VULKAN_WORK:-$HOME/vulkan-port}"
VERSION="${VULKAN_VERSION:-1.4.363.0}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
PORT_DIR="$ROOT/tools/ladybird-port"

[ -f "$MLIBC_ROOT/lib/libc.so" ] || { echo "missing $MLIBC_ROOT/lib/libc.so; run tools/build-mlibc.sh" >&2; exit 2; }
mkdir -p "$WORK" "$OUT"

# name sha512 (vcpkg's ports/vulkan-headers and vulkan-loader at Ladybird's baseline)
fetch() {
  local repo="$1" sum="$2" dir="$WORK/$1-$VERSION"
  [ -d "$dir" ] && return 0
  curl -sfL "https://github.com/KhronosGroup/$repo/archive/vulkan-sdk-$VERSION.tar.gz" -o "$WORK/$repo.tar.gz"
  echo "$sum  $WORK/$repo.tar.gz" | sha512sum -c --quiet
  mkdir -p "$dir"
  tar -C "$dir" --strip-components=1 -xzf "$WORK/$repo.tar.gz"
  rm -f "$WORK/$repo.tar.gz"
}
fetch Vulkan-Headers 262e4fabdcea0e13c18aac831b2ad6d99d17c83ae0e740d658792a5f48985befe128e9cd6e69309b21580eda17aecf564359379344300bf2a352a95830f9f944
fetch Vulkan-Loader dc1884b0af24b94c974aa4526e3534625a187effe21088adfebeda94179ebe5ee789e7839765f20a1b1a460aa05a64bf1247310dc5649e61ba90dcb8647915b9
# VK_INSTANTOS_surface through the loader (vkCreateInstantOSSurfaceINSTANTOS).
python3 "$ROOT/tools/vulkan-loader-port/patch-loader.py" "$WORK/Vulkan-Loader-$VERSION"

# The headers into a prefix of their own (the sysroot's vulkan/ is Mesa's, with
# VK_INSTANTOS_surface).
HEADERS="$WORK/headers"
cmake -S "$WORK/Vulkan-Headers-$VERSION" -B "$WORK/headers-build" -G Ninja -DCMAKE_INSTALL_PREFIX="$HEADERS" \
  -DVULKAN_HEADERS_ENABLE_MODULE=OFF -DVULKAN_HEADERS_ENABLE_TESTS=OFF > /dev/null
cmake --install "$WORK/headers-build" > /dev/null

# The loader is C only (instantos-c++, which prepare.sh links, is not needed).
# -I, since instantos-cc puts the sysroot's -isystem (Mesa's older vulkan/) first.
cmake -S "$WORK/Vulkan-Loader-$VERSION" -B "$WORK/loader-build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$PORT_DIR/toolchain.cmake" -DCMAKE_FIND_ROOT_PATH="$HEADERS" \
  -DVulkanHeaders_DIR="$HEADERS/share/cmake/VulkanHeaders" -DCMAKE_C_FLAGS="-I$HEADERS/include" \
  -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib -DBUILD_TESTS=OFF \
  -DBUILD_WSI_XCB_SUPPORT=OFF -DBUILD_WSI_XLIB_SUPPORT=OFF -DBUILD_WSI_WAYLAND_SUPPORT=OFF \
  -DBUILD_WSI_DIRECTFB_SUPPORT=OFF -DPython3_EXECUTABLE="$(command -v python3)" > "$WORK/loader-configure.log"
ninja -C "$WORK/loader-build" > "$WORK/loader-build.log"
LIB="$(readlink -f "$WORK/loader-build/loader/libvulkan.so.1")"
llvm-strip --strip-unneeded -o "$OUT/libvulkan.so.1" "$LIB"

# vk-probe, linked against the loader (NEEDED libvulkan.so.1).
"$PORT_DIR/instantos-cc" -O2 -Wall -I"$HEADERS/include" "$ROOT/tools/mesa-tests/vk_probe.c" \
  -L"$WORK/loader-build/loader" -lvulkan -o "$OUT/vk-probe"
llvm-strip "$OUT/vk-probe"
llvm-readelf -d "$OUT/vk-probe" | grep -q 'NEEDED.*libvulkan.so.1' || { echo "vk-probe does not need libvulkan.so.1" >&2; exit 1; }
ls -la "$OUT"
printf 'Vulkan loader %s and vk-probe in %s (rerun cmake to bundle them)\n' "$VERSION" "$OUT"
