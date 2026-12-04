#!/usr/bin/env bash
# Cross-build Ninja for InstantOS: one mlibc PIE, `ninja`, with LLVM's libc++
# linked in statically, as a Store item (build/ninja/item: meta + files/bin/ninja,
# a "package", so it unpacks into /usr or ~/.local). tools/store/publish.py
# takes the item on the store's server.
#
# Ninja uses iostreams, which the sysroot's libc++ (tools/build-libcxx.sh, made
# for Mesa) leaves out, so this first builds the full libc++ (localization,
# wide characters, filesystem) with the Ladybird port's compiler settings
# (x86_64-unknown-linux-musl: __linux__ is defined) into build/libcxx-full,
# beside the sysroot and not in it. LIBCXX_FORCE=1 builds it again.
#
# NINJA_TESTS=1 (the default) also builds Ninja's own unit tests with
# GoogleTest as build/ninja/ninja_test, which tools/run-ninja-check.sh runs
# in the OS; it is not part of the item.
#
# Prerequisites: tools/build-mlibc.sh. The trees are kept in WSL (~/ninja-port,
# ~/libcxx-port).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
MLIBC_ROOT="${MLIBC_ROOT:-$BUILD_DIR/mlibc-root}"
LIBCXX_ROOT="${LIBCXX_ROOT:-$BUILD_DIR/libcxx-full}"
NINJA_VERSION="${NINJA_VERSION:-1.13.1}"
NINJA_SHA256="${NINJA_SHA256:-f0055ad0369bf2e372955ba55128d000cfcc21777057806015b45e4accbebf23}"
NINJA_URL="${NINJA_URL:-https://github.com/ninja-build/ninja/archive/refs/tags/v${NINJA_VERSION}.tar.gz}"
GTEST_VERSION="${GTEST_VERSION:-1.16.0}"
GTEST_SHA256="${GTEST_SHA256:-78c676fc63881529bf97bf9d45948d905a66833fbfa5318ea2cd7478cb98f399}"
GTEST_URL="${GTEST_URL:-https://github.com/google/googletest/releases/download/v${GTEST_VERSION}/googletest-${GTEST_VERSION}.tar.gz}"
WORK_DIR="${WORK_DIR:-$HOME/ninja-port}"
SRC_DIR="$WORK_DIR/ninja-$NINJA_VERSION"
OBJ_DIR="$WORK_DIR/build"
OUT_DIR="${OUT_DIR:-$BUILD_DIR/ninja}"
CXX="${CXX:-clang++}"
STRIP="${STRIP:-llvm-strip}"
PORT_INCLUDE="$ROOT/tools/ladybird-port/include"

if [ ! -f "$MLIBC_ROOT/lib/crt1.o" ] || [ ! -f "$MLIBC_ROOT/lib/libc.so" ]; then
  printf 'mlibc sysroot missing (%s); run tools/build-mlibc.sh first\n' "$MLIBC_ROOT" >&2
  exit 2
fi

fetch() { # URL FILE SHA256
  [ -f "$2" ] || { printf 'fetching %s\n' "$1"; curl -fsSL "$1" -o "$2"; }
  echo "$3  $2" | sha256sum -c --quiet - || { echo "$2 does not have the pinned checksum: not building it" >&2; exit 1; }
}

# The full libc++, once.
mkdir -p "$WORK_DIR/cc"
if [ "${LIBCXX_FORCE:-0}" = 1 ] || [ ! -f "$LIBCXX_ROOT/lib/libc++.a" ] || [ ! -f "$LIBCXX_ROOT/include/c++/v1/sstream" ]; then
  ln -sf "$ROOT/tools/ladybird-port/instantos-cc" "$WORK_DIR/cc/instantos-cc"
  ln -sf "$ROOT/tools/ladybird-port/instantos-cc" "$WORK_DIR/cc/instantos-c++"
  LIBCXX_FULL=1 LIBCXX_PREFIX="$LIBCXX_ROOT" LIBCXX_CCW="$WORK_DIR/cc" LIBCXX_OBJ="$HOME/libcxx-port/build-full-local" \
    MLIBC_ROOT="$MLIBC_ROOT" bash "$ROOT/tools/build-libcxx.sh"
fi

fetch "$NINJA_URL" "$WORK_DIR/ninja-$NINJA_VERSION.tar.gz" "$NINJA_SHA256"
rm -rf "$SRC_DIR"
tar -C "$WORK_DIR" -xf "$WORK_DIR/ninja-$NINJA_VERSION.tar.gz"

# What tools/ladybird-port/instantos-cc gives, with the full libc++'s headers.
CXXFLAGS="--target=x86_64-unknown-linux-musl --sysroot=$MLIBC_ROOT -nostdlibinc -nostdinc++ -D_GNU_SOURCE -D__INSTANTOS__=1 \
  -fno-stack-protector -fPIE -O2 -std=c++14 -Wall -Wno-deprecated -Wno-unused-parameter -fno-rtti -fno-exceptions \
  -isystem $LIBCXX_ROOT/include/c++/v1 -isystem $PORT_INCLUDE -isystem $MLIBC_ROOT/include \
  -DUSE_PPOLL -DNINJA_HAVE_GETLOADAVG=1"
BUILTINS="$(ls /usr/lib/llvm-20/lib/clang/20/lib/linux/libclang_rt.builtins-x86_64.a 2>/dev/null || true)"
LDFLAGS="--target=x86_64-unknown-linux-musl --sysroot=$MLIBC_ROOT -fuse-ld=lld -nostdlib -nostdlib++ -pie -L$MLIBC_ROOT/lib \
  -Wl,--build-id=sha1 -Wl,--gc-sections -Wl,--dynamic-linker,/lib/mlibc/ld-instantos.so -Wl,-rpath,/lib/mlibc"
LIBS="$LIBCXX_ROOT/lib/libc++.a $LIBCXX_ROOT/lib/libc++abi.a $LIBCXX_ROOT/lib/libunwind.a $BUILTINS -lc"

LIB_SRCS="build_log build clean clparser dyndep dyndep_parser debug_flags deps_log disk_interface edit_distance
  elide_middle eval_env graph graphviz jobserver json line_printer manifest_parser metrics missing_deps parser
  real_command_runner state status_printer string_piece_util util version depfile_parser lexer
  jobserver-posix subprocess-posix"
TEST_SRCS="build_log_test build_test clean_test clparser_test depfile_parser_test deps_log_test disk_interface_test
  dyndep_parser_test edit_distance_test elide_middle_test explanations_test graph_test jobserver_test json_test lexer_test
  manifest_parser_test missing_deps_test state_test string_piece_util_test subprocess_test util_test
  ninja_test test"

rm -rf "$OBJ_DIR"; mkdir -p "$OBJ_DIR/test"
compile() { # FLAGS... -- OUTDIR NAMES...
  local flags=() ; while [ "$1" != -- ]; do flags+=("$1"); shift; done; shift
  local out="$1"; shift
  local running=0 name
  for name in "$@"; do
    $CXX $CXXFLAGS "${flags[@]}" -c "$SRC_DIR/src/$name.cc" -o "$out/$name.o" &
    running=$((running + 1))
    if [ "$running" -ge "$(nproc)" ]; then wait -n || { wait; echo "compile failed" >&2; exit 1; }; running=$((running - 1)); fi
  done
  wait
  for name in "$@"; do [ -f "$out/$name.o" ] || { echo "compile failed: $name.cc" >&2; exit 1; }; done
}
compile -- "$OBJ_DIR" $LIB_SRCS ninja
LIB_OBJS=(); for name in $LIB_SRCS; do LIB_OBJS+=("$OBJ_DIR/$name.o"); done
$CXX $LDFLAGS "$MLIBC_ROOT/lib/crt1.o" "$OBJ_DIR/ninja.o" "${LIB_OBJS[@]}" $LIBS -o "$OBJ_DIR/ninja"

rm -rf "$OUT_DIR"
ITEM="$OUT_DIR/item"
mkdir -p "$ITEM/files/bin" "$ITEM/files/share/doc/ninja"
cp "$OBJ_DIR/ninja" "$ITEM/files/bin/ninja"
"$STRIP" "$ITEM/files/bin/ninja"
chmod 755 "$ITEM/files/bin/ninja"
cp "$SRC_DIR/COPYING" "$SRC_DIR/README.md" "$ITEM/files/share/doc/ninja/"
cp "$SRC_DIR/doc/manual.asciidoc" "$ITEM/files/share/doc/ninja/manual.txt"
cat > "$ITEM/meta" <<EOF
kind=package
name=Ninja
version=$NINJA_VERSION
summary=A small build system with a focus on speed
description=Ninja $NINJA_VERSION runs the commands of a build.ninja file, as many at once as the PC has processors, and only those whose inputs changed. Use it with gcc from the Store for projects that ship ninja files; its manual is in share/doc/ninja.
category=Developer tools
publisher=The Ninja authors
license=Apache 2.0
icon=terminal
tone=grey
EOF

if [ "${NINJA_TESTS:-1}" = 1 ]; then
  GTEST="$WORK_DIR/googletest-$GTEST_VERSION"
  fetch "$GTEST_URL" "$WORK_DIR/googletest-$GTEST_VERSION.tar.gz" "$GTEST_SHA256"
  rm -rf "$GTEST"; tar -C "$WORK_DIR" -xf "$WORK_DIR/googletest-$GTEST_VERSION.tar.gz"
  # Without RTTI and exceptions, like Ninja itself (GoogleTest does without).
  # Its death tests fork: mlibc has no clone().
  TEST_FLAGS=(-DGTEST_HAS_CLONE=0 -isystem "$GTEST/googletest/include")
  $CXX $CXXFLAGS "${TEST_FLAGS[@]}" -I"$GTEST/googletest" -c "$GTEST/googletest/src/gtest-all.cc" -o "$OBJ_DIR/test/gtest-all.o"
  compile "${TEST_FLAGS[@]}" -- "$OBJ_DIR/test" $TEST_SRCS
  TEST_OBJS=(); for name in $TEST_SRCS; do TEST_OBJS+=("$OBJ_DIR/test/$name.o"); done
  $CXX $LDFLAGS "$MLIBC_ROOT/lib/crt1.o" "${TEST_OBJS[@]}" "$OBJ_DIR/test/gtest-all.o" "${LIB_OBJS[@]}" $LIBS -o "$OUT_DIR/ninja_test"
  "$STRIP" "$OUT_DIR/ninja_test"
fi

printf 'Ninja built: %s\n' "$ITEM"
ls -l "$ITEM/files/bin/ninja" "$OUT_DIR"/ninja_test 2>/dev/null
