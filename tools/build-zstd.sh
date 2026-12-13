#!/usr/bin/env bash
# Cross-builds zstd's decoder (libzstd's common + decompress parts, static)
# into the mlibc sysroot, for /bin/zupdate: the system update's binary patches
# are `zstd --patch-from` frames (plans/update-service.md, "Deltas").
#
# Produces $MLIBC_ROOT/lib/libzstd.a and include/zstd.h, zstd_errors.h.
# Prerequisites: tools/build-mlibc.sh first.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
MLIBC_ROOT="${MLIBC_ROOT:-$BUILD_DIR/mlibc-root}"
ZSTD_VERSION=1.5.7
ZSTD_SHA256=eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3
ZSTD_URL="https://github.com/facebook/zstd/releases/download/v$ZSTD_VERSION/zstd-$ZSTD_VERSION.tar.gz"
WORK_DIR="${WORK_DIR:-$BUILD_DIR/zstd-port}"
SRC_DIR="$WORK_DIR/zstd-$ZSTD_VERSION"
CC="${CC:-clang}"
AR="${AR:-llvm-ar}"

[ -f "$MLIBC_ROOT/lib/libc.so" ] || { echo "mlibc sysroot missing ($MLIBC_ROOT); run tools/build-mlibc.sh first" >&2; exit 2; }

mkdir -p "$WORK_DIR"
if [ ! -d "$SRC_DIR" ]; then
  curl -fsSL "$ZSTD_URL" -o "$WORK_DIR/zstd.tar.gz"
  echo "$ZSTD_SHA256  $WORK_DIR/zstd.tar.gz" | sha256sum -c --quiet
  tar -C "$WORK_DIR" -xf "$WORK_DIR/zstd.tar.gz"
fi

CFLAGS="--target=x86_64-unknown-elf -ffreestanding -fPIC -fno-stack-protector -nostdlibinc -isystem $MLIBC_ROOT/include
  -D_GNU_SOURCE -O2 -DZSTD_DISABLE_ASM -DZSTD_LEGACY_SUPPORT=0 -DZSTD_MULTITHREAD=0 -DXXH_NAMESPACE=ZSTD_ -DDEBUGLEVEL=0"
obj="$WORK_DIR/obj"; rm -rf "$obj"; mkdir -p "$obj"
for c in "$SRC_DIR"/lib/common/*.c "$SRC_DIR"/lib/decompress/*.c; do
  # shellcheck disable=SC2086
  "$CC" $CFLAGS -c "$c" -o "$obj/$(basename "${c%.c}").o"
done
rm -f "$MLIBC_ROOT/lib/libzstd.a"
"$AR" rcs "$MLIBC_ROOT/lib/libzstd.a" "$obj"/*.o
cp "$SRC_DIR/lib/zstd.h" "$SRC_DIR/lib/zstd_errors.h" "$MLIBC_ROOT/include/"
echo "zstd $ZSTD_VERSION (decoder): $MLIBC_ROOT/lib/libzstd.a"
