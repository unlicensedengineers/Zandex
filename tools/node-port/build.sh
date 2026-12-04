#!/bin/bash
# Cross-builds Node.js for InstantOS in $PORT (default ~/node-port).
#
#   build.sh [MAKE TARGET...]     default: node (KEEP=0 goes on after errors)
#
# Node is told it targets Linux on x64. Its compiler for the target is the
# Ladybird port's instantos-cc (mlibc, LLVM 20's libc++ from build/mlibc-root);
# what the build itself runs (torque, mksnapshot, js2c, ICU's tools) is built
# for the host. Node's own start-up snapshot would need the target's node to
# run here, so it is left out (--without-node-snapshot).
set -e
here="$(cd "$(dirname "$0")" && pwd)"
TREE="$(cd "$here/../.." && pwd)"
PORT="${PORT:-$HOME/node-port}"
VERSION="${NODE_VERSION:-24.23.0}"
SHA256="${NODE_SHA256:-762120ef4b869f99a4225f6b5c469a6f62e103569b4888ae0f56da82e14b404e}"
SRC="$PORT/node-v$VERSION"
LLVM=/usr/lib/llvm-20/bin
[ -f "$TREE/build/mlibc-root/lib/libc++.so" ] || { echo "build/mlibc-root lacks libc++: tools/build-mlibc.sh, LIBCXX_FULL=1 tools/build-libcxx.sh" >&2; exit 1; }
[ -e "$TREE/tools/ladybird-port/instantos-c++" ] || ln -s instantos-cc "$TREE/tools/ladybird-port/instantos-c++"

mkdir -p "$PORT"
if [ ! -d "$SRC" ]; then
  cd "$PORT"
  [ -f "node-v$VERSION.tar.xz" ] || curl -fsSLO "https://nodejs.org/dist/v$VERSION/node-v$VERSION.tar.xz"
  echo "$SHA256  node-v$VERSION.tar.xz" | sha256sum -c
  tar -xf "node-v$VERSION.tar.xz"
fi
python3 "$here/patch-node.py" "$SRC"

cd "$SRC"
export MLIBC_ROOT="$TREE/build/mlibc-root"
export CC="$TREE/tools/ladybird-port/instantos-cc" CXX="$TREE/tools/ladybird-port/instantos-c++"
export AR="$LLVM/llvm-ar" NM="$LLVM/llvm-nm" RANLIB="$LLVM/llvm-ranlib"
export CC_host="$LLVM/clang" CXX_host="$LLVM/clang++" AR_host="$LLVM/llvm-ar"
export LINK="$CXX" LINK_host="$CXX_host"
ARGS="--dest-os=linux --dest-cpu=x64 --cross-compiling --without-node-snapshot --with-intl=full-icu --prefix=/usr ${NODE_CONFIGURE:-}"
if [ "$(cat out/.instantos-args 2>/dev/null)" != "$ARGS" ] || [ -n "${RECONFIGURE:-}" ]; then
  ./configure $ARGS
  echo "$ARGS" > out/.instantos-args
fi
[ $# -gt 0 ] || set -- node
# (gyp's ninja generator cannot build a host and a target toolset: both write the same generated files.)
KEEPGOING=; [ "${KEEP:-1}" = 1 ] || KEEPGOING=-k
make -C out BUILDTYPE=Release V="${V:-0}" -j "${JOBS:-6}" $KEEPGOING "$@"
