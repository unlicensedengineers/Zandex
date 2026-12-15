#!/usr/bin/env bash
# On hippo: packs the native LLVM (tools/build-zandex-llvm-native.sh), clang's
# resource directory with compiler-rt's builtins for zandex, and the sysroot
# (System/Headers, System/Libraries) into ~/zandex-llvm/zandex-llvm-os.tar.gz,
# laid out as llvm/ and sysroot/.
set -euo pipefail
Z="${ZANDEX_LLVM:-$HOME/zandex-llvm}"
P="$Z/package"
rm -rf "$P"; mkdir -p "$P"
mkdir -p "$P/llvm/bin" "$P/llvm/lib/clang/20/lib"
for t in clang-20 lld llvm-ar llvm-nm llvm-objcopy llvm-objdump llvm-readobj llvm-size llvm-symbolizer; do
  cp -a "$Z/native-install/bin/$t" "$P/llvm/bin/"
done
for l in clang clang++ clang-cpp; do ln -s clang-20 "$P/llvm/bin/$l"; done
ln -s lld "$P/llvm/bin/ld.lld"
for l in llvm-ranlib; do ln -s llvm-ar "$P/llvm/bin/$l"; done
for l in llvm-strip; do ln -s llvm-objcopy "$P/llvm/bin/$l"; done
ln -s llvm-readobj "$P/llvm/bin/llvm-readelf"
cp -a "$Z/native-install/lib/clang/20/include" "$P/llvm/lib/clang/20/"
cp -a "$Z/install/lib/clang/20/lib/x86_64-unknown-zandex" "$P/llvm/lib/clang/20/lib/"
find "$P/llvm/bin" -type f -exec "$Z/install/bin/llvm-strip" {} +
cp -a "$Z/sysroot" "$P/sysroot"
tar -C "$P" -czf "$Z/zandex-llvm-os.tar.gz" llvm sysroot
du -sh "$P" "$Z/zandex-llvm-os.tar.gz"
