#!/usr/bin/env bash
# Cross-build the Insty toolchain for Zandex: the compiler `insty` and the
# package manager `cloud`, as mlibc PIEs with LLVM's full libc++ linked in
# statically (both use std::filesystem, which the sysroot's libc++ leaves out),
# packed as the Store item build/insty/item (a "package": it unpacks into /usr
# or ~/.local):
#
#   bin/insty               a sh script running lib/insty/insty
#   bin/cloud               the package manager (https through a static libcurl
#                           and the system's OpenSSL)
#   lib/insty/insty         the compiler, which finds its standard library
#   lib/insty/libs/...      beside itself (/proc/self/exe)
#   share/doc/insty/...
#
# Built for Zandex (__INSTANTOS__) the compiler targets x86_64_instantos by
# default and links with its built-in ELF linker against /lib/mlibc, so it needs
# nothing else in the OS; `cloud build` runs it.
#
# Sources: INSTY_SRC (default ~/insty-src) holding Compiler/ and Cloud/, the
# InstyLang repositories. Prerequisites in the sysroot, as for Git:
# tools/build-mlibc.sh, tools/build-zlib.sh, tools/build-openssl.sh,
# tools/build-libcurl.sh. Run on hippo. The full libc++ is built once into
# build/libcxx-full (LIBCXX_FORCE=1 again), as tools/build-ninja.sh does.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
MLIBC_ROOT="${MLIBC_ROOT:-$BUILD_DIR/mlibc-root}"
LIBCXX_ROOT="${LIBCXX_ROOT:-$BUILD_DIR/libcxx-full}"
INSTY_SRC="${INSTY_SRC:-$HOME/insty-src}"
WORK_DIR="${WORK_DIR:-$HOME/insty-port}"
OUT_DIR="${OUT_DIR:-$BUILD_DIR/insty}"
INSTY_VERSION="${INSTY_VERSION:-0.1.0}"
LLVM="${LLVM_BIN:-/usr/lib/llvm-20/bin}"
CC="$LLVM/clang"; CXX="$LLVM/clang++"; STRIP="$LLVM/llvm-strip"
PORT_INCLUDE="$ROOT/tools/ladybird-port/include"
JOBS="${JOBS:-$(nproc)}"

for f in lib/crt1.o lib/libc.so lib/libz.a lib/libssl.so.3 lib/libcrypto.so.3 lib/libcurl.a include/curl/curl.h; do
  [ -f "$MLIBC_ROOT/$f" ] || { echo "missing $MLIBC_ROOT/$f (see the prerequisites at the top)" >&2; exit 2; }
done
[ -d "$INSTY_SRC/Compiler/src" ] && [ -d "$INSTY_SRC/Cloud/src" ] || { echo "no Insty sources in $INSTY_SRC" >&2; exit 2; }

# The full libc++, once.
mkdir -p "$WORK_DIR/cc"
if [ "${LIBCXX_FORCE:-0}" = 1 ] || [ ! -f "$LIBCXX_ROOT/lib/libc++.a" ] || [ ! -f "$LIBCXX_ROOT/include/c++/v1/filesystem" ]; then
  ln -sf "$ROOT/tools/ladybird-port/instantos-cc" "$WORK_DIR/cc/instantos-cc"
  ln -sf "$ROOT/tools/ladybird-port/instantos-cc" "$WORK_DIR/cc/instantos-c++"
  LIBCXX_FULL=1 LIBCXX_PREFIX="$LIBCXX_ROOT" LIBCXX_CCW="$WORK_DIR/cc" LIBCXX_OBJ="$HOME/libcxx-port/build-full-insty" \
    MLIBC_ROOT="$MLIBC_ROOT" bash "$ROOT/tools/build-libcxx.sh"
fi

COMMON=(--target=x86_64-unknown-linux-musl --sysroot="$MLIBC_ROOT" -nostdlibinc -D_GNU_SOURCE -D__INSTANTOS__=1
  -fno-stack-protector -fPIE -O2 -ffunction-sections -fdata-sections)
CFLAGS=("${COMMON[@]}" -isystem "$PORT_INCLUDE" -isystem "$MLIBC_ROOT/include")
CXXFLAGS=("${COMMON[@]}" -nostdinc++ -std=c++23 -Wno-deprecated -isystem "$LIBCXX_ROOT/include/c++/v1"
  -isystem "$PORT_INCLUDE" -isystem "$MLIBC_ROOT/include")
BUILTINS="$(ls "$LLVM"/../lib/clang/*/lib/linux/libclang_rt.builtins-x86_64.a 2>/dev/null | head -1 || true)"
LDFLAGS=(--target=x86_64-unknown-linux-musl --sysroot="$MLIBC_ROOT" -fuse-ld=lld -nostdlib -nostdlib++ -pie
  -L"$MLIBC_ROOT/lib" -Wl,--build-id=sha1 -Wl,--gc-sections -Wl,--icf=all
  -Wl,--dynamic-linker,/lib/mlibc/ld-instantos.so -Wl,-rpath,/lib/mlibc "$MLIBC_ROOT/lib/crt1.o")
CXXLIBS=("$LIBCXX_ROOT/lib/libc++.a" "$LIBCXX_ROOT/lib/libc++abi.a" "$LIBCXX_ROOT/lib/libunwind.a")
[ -n "$BUILTINS" ] && CXXLIBS+=("$BUILTINS")

# compile OUTDIR SRCROOT FILES...: objects in parallel, named by their path.
compile() {
  local out="$1" src="$2"; shift 2
  local running=0 f o
  mkdir -p "$out"
  for f in "$@"; do
    o="$out/$(echo "$f" | tr / _).o"
    case "$f" in
      *.c) "$CC" "${CFLAGS[@]}" "${EXTRA[@]}" -c "$src/$f" -o "$o" & ;;
      *)   "$CXX" "${CXXFLAGS[@]}" "${EXTRA[@]}" -c "$src/$f" -o "$o" & ;;
    esac
    running=$((running + 1))
    if [ "$running" -ge "$JOBS" ]; then wait -n || { wait; echo "compile failed" >&2; exit 1; }; running=$((running - 1)); fi
  done
  wait
  for f in "$@"; do [ -f "$out/$(echo "$f" | tr / _).o" ] || { echo "compile failed: $f" >&2; exit 1; }; done
}

# The compiler: every source under src/ (the CMake libraries' union) and Fadec.
C="$INSTY_SRC/Compiler"
rm -rf "$WORK_DIR/obj"; mkdir -p "$WORK_DIR/obj"
mapfile -t CSRCS < <(cd "$C" && find src -name '*.cpp' | sort; echo third_party/fadec/encode2.c)
EXTRA=(-I"$C/include" -I"$C/third_party/fadec")
compile "$WORK_DIR/obj/compiler" "$C" "${CSRCS[@]}"
"$CXX" "${LDFLAGS[@]}" "$WORK_DIR"/obj/compiler/*.o "${CXXLIBS[@]}" -lc -o "$WORK_DIR/insty"

# The package manager.
K="$INSTY_SRC/Cloud"
EXTRA=(-I"$K/include" -I"$K/src")
compile "$WORK_DIR/obj/cloud" "$K" src/cloud.cpp src/cloudServer/core.cpp
"$CXX" "${LDFLAGS[@]}" "$WORK_DIR"/obj/cloud/*.o "$MLIBC_ROOT/lib/libcurl.a" -lssl -lcrypto "$MLIBC_ROOT/lib/libz.a" \
  "${CXXLIBS[@]}" -lc -o "$WORK_DIR/cloud"

rm -rf "$OUT_DIR"
ITEM="$OUT_DIR/item"
mkdir -p "$ITEM/files/bin" "$ITEM/files/lib/insty" "$ITEM/files/share/doc/insty"
cp "$WORK_DIR/insty" "$ITEM/files/lib/insty/insty"
cp "$WORK_DIR/cloud" "$ITEM/files/bin/cloud"
"$STRIP" "$ITEM/files/lib/insty/insty" "$ITEM/files/bin/cloud"
cp -r "$C/libs" "$ITEM/files/lib/insty/libs"
cat > "$ITEM/files/bin/insty" <<'EOF'
#!/bin/sh
# The compiler lives with its standard library in lib/insty.
exec "$(dirname "$0")/../lib/insty/insty" "$@"
EOF
chmod 755 "$ITEM/files/bin/insty" "$ITEM/files/bin/cloud" "$ITEM/files/lib/insty/insty"
for d in README.md LICENSE; do [ -f "$C/$d" ] && cp "$C/$d" "$ITEM/files/share/doc/insty/"; done
cat > "$ITEM/meta" <<EOF
kind=package
name=Insty
version=$INSTY_VERSION
summary=The Insty programming language: compiler and the cloud package manager
description=insty compiles Insty programs into Zandex programs with its own linker; cloud makes projects (cloud init, cloud build, cloud run) and gets packages from pkg.insty.land. The standard library is in lib/insty/libs.
category=Developer tools
publisher=InstyLang
license=See github.com/InstyLang
icon=terminal
tone=grey
EOF

printf 'Insty built: %s\n' "$ITEM"
ls -l "$ITEM/files/bin" "$ITEM/files/lib/insty/insty"
