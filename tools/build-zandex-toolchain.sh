#!/usr/bin/env bash
# The whole native toolchain in order (hippo): the cross clang, the runtimes
# (compiler-rt builtins and crt, libunwind, libc++abi, libc++), LLVM built for
# Zandex, then the package for the OS (tools/zandex-llvm-check/package.sh) and
# the C++ check cross-compiled into $ZANDEX_LLVM/test/hello.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
Z="${ZANDEX_LLVM:-$HOME/zandex-llvm}"
bash "$ROOT/tools/build-zandex-llvm.sh"
bash "$ROOT/tools/build-zandex-runtimes.sh"
bash "$ROOT/tools/build-zandex-llvm-native.sh" | tail -3
bash "$ROOT/tools/zandex-llvm-check/package.sh"
mkdir -p "$Z/test"
"$Z/install/bin/clang++" --target=x86_64-unknown-zandex --sysroot="$Z/sysroot" -O2 -std=c++20 \
  "$ROOT/tools/zandex-libc-check/cxx_check.cpp" -o "$Z/test/hello"
echo "zandex toolchain: done"
