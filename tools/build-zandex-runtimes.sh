#!/usr/bin/env bash
# The runtimes of x86_64-unknown-zandex (plans/native-toolchain.md step 2), with
# the cross clang of tools/build-zandex-llvm.sh: the sysroot ($ZANDEX_LLVM/sysroot:
# the native C library's headers in /System/Headers, its libraries in
# /System/Libraries), compiler-rt's builtins (clang's resource directory), then
# libunwind, libc++abi and libc++ (shared and static, full: locale, wide
# characters, filesystem, threads) into the sysroot.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ZANDEX_LLVM="${ZANDEX_LLVM:-$HOME/zandex-llvm}"
SRC="$ZANDEX_LLVM/llvm-project-20.1.8.src"
LLVM="$ZANDEX_LLVM/install"
SYSROOT="$ZANDEX_LLVM/sysroot"
LIBC="${ZANDEX_ROOT:-$ROOT/build/zandex-root}"

rm -rf "$SYSROOT"
mkdir -p "$SYSROOT/System/Headers" "$SYSROOT/System/Libraries"
cp -a "$LIBC/include/." "$SYSROOT/System/Headers/"
cp -a "$LIBC/lib/." "$SYSROOT/System/Libraries/"
python3 "$ROOT/tools/llvm-zandex/patch-runtimes.py" "$SRC"

TC="$ZANDEX_LLVM/zandex.cmake"
cat > "$TC" <<TOOLCHAIN
set(CMAKE_SYSTEM_NAME Zandex)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_SYSROOT "$SYSROOT")
set(CMAKE_C_COMPILER "$LLVM/bin/clang")
set(CMAKE_CXX_COMPILER "$LLVM/bin/clang++")
set(CMAKE_ASM_COMPILER "$LLVM/bin/clang")
set(CMAKE_C_COMPILER_TARGET x86_64-unknown-zandex)
set(CMAKE_CXX_COMPILER_TARGET x86_64-unknown-zandex)
set(CMAKE_ASM_COMPILER_TARGET x86_64-unknown-zandex)
set(CMAKE_AR "$LLVM/bin/llvm-ar")
set(CMAKE_RANLIB "$LLVM/bin/llvm-ranlib")
set(CMAKE_NM "$LLVM/bin/llvm-nm")
set(CMAKE_STRIP "$LLVM/bin/llvm-strip")
list(APPEND CMAKE_MODULE_PATH "$ROOT/tools/llvm-zandex/cmake")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
TOOLCHAIN

RESOURCE="$("$LLVM/bin/clang" -print-resource-dir)"
B="$ZANDEX_LLVM/build-builtins"
rm -rf "$B"
cmake -G Ninja -S "$SRC/compiler-rt/lib/builtins" -B "$B" -DCMAKE_TOOLCHAIN_FILE="$TC" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
  -DCOMPILER_RT_DEFAULT_TARGET_ONLY=ON -DCOMPILER_RT_BUILD_CRT=ON -DLLVM_ENABLE_PER_TARGET_RUNTIME_DIR=ON \
  -DCMAKE_INSTALL_PREFIX="$RESOURCE" -DCOMPILER_RT_INSTALL_PATH="$RESOURCE" >/dev/null
ninja -C "$B" install >/dev/null

R="$ZANDEX_LLVM/build-runtimes"
rm -rf "$R"
cmake -G Ninja -S "$SRC/runtimes" -B "$R" -DCMAKE_TOOLCHAIN_FILE="$TC" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
  -DCMAKE_INSTALL_PREFIX="$SYSROOT/System" \
  -DLLVM_ENABLE_RUNTIMES="libunwind;libcxxabi;libcxx" \
  -DLIBUNWIND_INSTALL_LIBRARY_DIR=Libraries -DLIBCXXABI_INSTALL_LIBRARY_DIR=Libraries \
  -DLIBCXX_INSTALL_LIBRARY_DIR=Libraries -DLIBCXX_INSTALL_INCLUDE_DIR=Headers/c++/v1 \
  -DLIBCXX_INSTALL_INCLUDE_TARGET_DIR=Headers/c++/v1 -DLIBCXXABI_INSTALL_INCLUDE_DIR=Headers/c++/v1 \
  -DLIBUNWIND_INSTALL_INCLUDE_DIR=Headers \
  -DLIBCXX_ENABLE_SHARED=ON -DLIBCXXABI_ENABLE_SHARED=ON -DLIBUNWIND_ENABLE_SHARED=ON \
  -DLIBCXX_ENABLE_STATIC=ON -DLIBCXXABI_ENABLE_STATIC=ON -DLIBUNWIND_ENABLE_STATIC=ON \
  -DLIBCXX_CXX_ABI=libcxxabi -DLIBCXXABI_USE_LLVM_UNWINDER=ON -DLIBCXXABI_ENABLE_STATIC_UNWINDER=OFF \
  -DLIBCXX_HAS_PTHREAD_API=ON -DLIBCXXABI_HAS_PTHREAD_API=ON -DLIBUNWIND_ENABLE_THREADS=ON \
  -DLIBCXXABI_HAS_CXA_THREAD_ATEXIT_IMPL=OFF -DLIBCXX_EXTRA_SITE_DEFINES=_LIBCPP_PROVIDES_DEFAULT_RUNE_TABLE \
  -DLIBCXX_ENABLE_LOCALIZATION=ON -DLIBCXX_ENABLE_WIDE_CHARACTERS=ON -DLIBCXX_ENABLE_FILESYSTEM=ON \
  -DLIBCXX_ENABLE_RANDOM_DEVICE=ON -DLIBCXX_ENABLE_TIME_ZONE_DATABASE=OFF -DLIBCXX_ENABLE_MONOTONIC_CLOCK=ON \
  -DLIBCXX_USE_COMPILER_RT=ON -DLIBCXXABI_USE_COMPILER_RT=ON -DLIBUNWIND_USE_COMPILER_RT=ON \
  -DLIBCXX_HAS_ATOMIC_LIB=OFF -DLIBCXXABI_HAS_ATOMIC_LIB=OFF \
  -DLIBCXX_INCLUDE_TESTS=OFF -DLIBCXX_INCLUDE_BENCHMARKS=OFF -DLIBCXXABI_INCLUDE_TESTS=OFF \
  -DLIBUNWIND_INCLUDE_TESTS=OFF -DLIBCXX_INCLUDE_DOCS=OFF -DLIBUNWIND_INCLUDE_DOCS=OFF >/dev/null
ninja -C "$R" install >/dev/null
echo "zandex runtimes installed into $SYSROOT"
