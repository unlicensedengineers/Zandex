#!/usr/bin/env bash
# LLVM for Zandex itself (plans/native-toolchain.md step 3): clang, lld and the
# LLVM tools cross-built for x86_64-unknown-zandex with the cross toolchain of
# tools/build-zandex-llvm.sh and the sysroot of tools/build-zandex-runtimes.sh;
# tablegen comes from the host build. Statically linked against LLVM's own
# libraries (one clang file, no libLLVM.so to find); libc++ shared from
# /System/Libraries. Installs to $ZANDEX_LLVM/native-install.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ZANDEX_LLVM="${ZANDEX_LLVM:-$HOME/zandex-llvm}"
SRC="$ZANDEX_LLVM/llvm-project-20.1.8.src"
HOST="$ZANDEX_LLVM/build-host/bin"
B="$ZANDEX_LLVM/build-native"
python3 "$ROOT/tools/llvm-zandex/patch-llvm.py" "$SRC"
[ "${FRESH:-0}" = 1 ] && rm -rf "$B"
cmake -G Ninja -S "$SRC/llvm" -B "$B" -DCMAKE_TOOLCHAIN_FILE="$ZANDEX_LLVM/zandex.cmake" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$ZANDEX_LLVM/native-install" \
  -DLLVM_ENABLE_PROJECTS="clang;lld" -DLLVM_TARGETS_TO_BUILD=X86 \
  -DLLVM_HOST_TRIPLE=x86_64-unknown-zandex -DLLVM_DEFAULT_TARGET_TRIPLE=x86_64-unknown-zandex \
  -DLLVM_NATIVE_TOOL_DIR="$HOST" -DLLVM_TABLEGEN="$HOST/llvm-tblgen" \
  -DCLANG_TABLEGEN="$HOST/clang-tblgen" -DLLVM_MIN_TABLEGEN="$HOST/llvm-min-tblgen" \
  -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_LIBEDIT=OFF \
  -DLLVM_ENABLE_LIBPFM=OFF -DLLVM_ENABLE_BACKTRACES=ON -DLLVM_ENABLE_CRASH_OVERRIDES=ON \
  -DLLVM_ENABLE_THREADS=ON -DLLVM_ENABLE_PIC=ON -DLLVM_ENABLE_RTTI=ON \
  -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF \
  -DLLVM_INCLUDE_UTILS=OFF -DCLANG_INCLUDE_TESTS=OFF -DCLANG_ENABLE_ARCMT=OFF \
  -DCLANG_ENABLE_STATIC_ANALYZER=OFF -DCLANG_DEFAULT_CXX_STDLIB=libc++ \
  -DCLANG_DEFAULT_RTLIB=compiler-rt -DCLANG_DEFAULT_UNWINDLIB=libunwind -DCLANG_DEFAULT_LINKER=lld \
  -DLLVM_INSTALL_TOOLCHAIN_ONLY=ON -DLLVM_TOOLCHAIN_TOOLS="llvm-ar;llvm-ranlib;llvm-nm;llvm-objdump;llvm-objcopy;llvm-strip;llvm-readelf;llvm-readobj;llvm-size;llvm-symbolizer;llvm-config" \
  >/dev/null
ninja -C "$B" -j"${JOBS:-6}" -k 1 install
echo "zandex native llvm installed: $ZANDEX_LLVM/native-install"
