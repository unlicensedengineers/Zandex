#!/usr/bin/env bash
# The cross toolchain for x86_64-unknown-zandex (plans/native-toolchain.md
# step 2): LLVM 20.1.8 with tools/llvm-zandex/patch-llvm.py, clang and lld for
# the build machine (hippo), X86 only. Installs to $ZANDEX_LLVM/install.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ZANDEX_LLVM="${ZANDEX_LLVM:-$HOME/zandex-llvm}"
VER=20.1.8
SHA=6898f963c8e938981e6c4a302e83ec5beb4630147c7311183cf61069af16333d
SRC="$ZANDEX_LLVM/llvm-project-$VER.src"
mkdir -p "$ZANDEX_LLVM"
cd "$ZANDEX_LLVM"
if [ ! -d "$SRC" ]; then
  [ -f llvm-project-$VER.src.tar.xz ] ||
    curl -sSL -o llvm-project-$VER.src.tar.xz \
      https://github.com/llvm/llvm-project/releases/download/llvmorg-$VER/llvm-project-$VER.src.tar.xz
  echo "$SHA  llvm-project-$VER.src.tar.xz" | sha256sum -c -
  tar -xf llvm-project-$VER.src.tar.xz
fi
python3 "$ROOT/tools/llvm-zandex/patch-llvm.py" "$SRC"
export PATH=/usr/lib/llvm-20/bin:$PATH
cmake -G Ninja -S "$SRC/llvm" -B "$ZANDEX_LLVM/build-host" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DLLVM_USE_LINKER=lld -DLLVM_ENABLE_PROJECTS="clang;lld" -DLLVM_TARGETS_TO_BUILD=X86 \
  -DLLVM_ENABLE_ASSERTIONS=OFF -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF \
  -DLLVM_INCLUDE_EXAMPLES=OFF -DCLANG_INCLUDE_TESTS=OFF -DLLVM_ENABLE_ZSTD=OFF \
  -DLLVM_INSTALL_UTILS=ON -DCMAKE_INSTALL_PREFIX="$ZANDEX_LLVM/install" >/dev/null
ninja -C "$ZANDEX_LLVM/build-host" -j"${JOBS:-6}" install >/dev/null
echo "zandex llvm installed: $ZANDEX_LLVM/install"
