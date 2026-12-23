#!/bin/bash
# Builds libzandex-cdm.so (the Widevine CDM's loader and glibc shim,
# zandex_cdm.h) and cdm-probe (probe/cdm_probe.cc), on hippo:
#
#   build.sh host     glibc, for this Linux machine: the probe runs the CDM here
#   build.sh zandex   mlibc (the Ladybird port's instantos-cc), for the OS
#
# Output in out-MODE/ beside this script (OUT=... elsewhere). Needs LLVM 20,
# Chromium's tree for the CDM interface header and LLVM's libunwind sources
# (CHROMIUM_SRC, default ~/chromium-port/src). The CDM itself is never built
# or shipped: Chrome's package or Chromium's component updater has it.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../../.." && pwd)"
MODE="${1:-host}"
OUT="${OUT:-$here/out-$MODE}"
CR="${CHROMIUM_SRC:-$HOME/chromium-port/src}"
UNW="$CR/third_party/libunwind/src"
mkdir -p "$OUT/obj"

case "$MODE" in
  host)
    CC=clang-20; CXX=clang++-20
    DEFS=""
    LIBS="-lpthread -ldl"
    ;;
  zandex)
    CC="$root/tools/ladybird-port/instantos-cc"; CXX="$root/tools/ladybird-port/instantos-c++"
    [ -x "$CXX" ] || ln -sf instantos-cc "$root/tools/ladybird-port/instantos-c++"
    DEFS="-DZANDEX_TARGET -idirafter $root/outside/iUserApps/outside/ilibcxx/include"
    LIBS=""
    ;;
  *) echo "usage: build.sh host|zandex" >&2; exit 2 ;;
esac

CFLAGS="-O2 -g -fPIC -fvisibility=hidden -fno-omit-frame-pointer -Wall -Wno-unused-function $DEFS"

# LLVM's libunwind, linked in and hidden: the CDM's unwinder (libgcc_s's role).
UFLAGS="-O2 -fPIC -fvisibility=hidden -funwind-tables -I$UNW/include -D_LIBUNWIND_IS_NATIVE_ONLY -D_LIBUNWIND_HIDE_SYMBOLS"
for f in UnwindLevel1.c UnwindLevel1-gcc-ext.c; do
  $CC $UFLAGS -std=c99 -c "$UNW/src/$f" -o "$OUT/obj/${f%.*}.o"
done
for f in UnwindRegistersRestore.S UnwindRegistersSave.S; do
  $CC $UFLAGS -c "$UNW/src/$f" -o "$OUT/obj/${f%.*}.o"
done
$CXX $UFLAGS -std=c++17 -fno-exceptions -fno-rtti -nostdinc++ -c "$UNW/src/libunwind.cpp" -o "$OUT/obj/libunwind.o"

$CC $CFLAGS -c "$here/loader.c" -o "$OUT/obj/loader.o"
$CC $CFLAGS -c "$here/glibc.c" -o "$OUT/obj/glibc.o"
$CC -shared -Wl,-soname,libzandex-cdm.so -Wl,--exclude-libs,ALL -Wl,-z,now \
  "$OUT/obj/loader.o" "$OUT/obj/glibc.o" "$OUT"/obj/Unwind*.o "$OUT/obj/libunwind.o" \
  $LIBS -o "$OUT/libzandex-cdm.so"

$CXX -std=c++20 -O1 -g -I"$CR" $DEFS -c "$here/probe/cdm_probe.cc" -o "$OUT/obj/cdm_probe.o"
$CXX "$OUT/obj/cdm_probe.o" -ldl -o "$OUT/cdm-probe"

echo "built $OUT/libzandex-cdm.so and $OUT/cdm-probe"
