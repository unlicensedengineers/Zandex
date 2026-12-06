#!/usr/bin/env bash
# Cross-builds Cisco's OpenH264 (BSD) as a static, position-independent
# library into the mlibc sysroot, for the system FFmpeg's H.264 encoder
# (tools/build-ffmpeg.sh, --enable-libopenh264), which the screen recorder
# (/bin/screenrec) uses. The C++ runtime it needs is the sysroot's static
# libc++ (FFmpeg links it into libavcodec).
#
# Out: $MLIBC_ROOT/{include/wels,lib/libopenh264.a,lib/pkgconfig/openh264.pc}.
# Tree in WSL (~/openh264-port, OPENH264_WORK). Needs tools/build-mlibc.sh,
# tools/build-libcxx.sh, nasm.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export MLIBC_ROOT="${MLIBC_ROOT:-$ROOT/build/mlibc-root}"
WORK="${OPENH264_WORK:-$HOME/openh264-port}"
VERSION="${OPENH264_VERSION:-2.5.0}"
SHA256="${OPENH264_SHA256:-94c8ca364db990047ec4ec3481b04ce0d791e62561ef5601443011bdc00825e3}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
[ -f "$MLIBC_ROOT/lib/libc.so" ] || { echo "missing $MLIBC_ROOT/lib/libc.so; run tools/build-mlibc.sh" >&2; exit 2; }
[ -f "$MLIBC_ROOT/lib/libc++.a" ] || { echo "missing $MLIBC_ROOT/lib/libc++.a; run tools/build-libcxx.sh" >&2; exit 2; }
command -v nasm > /dev/null || { echo "nasm is needed" >&2; exit 2; }

SRC="$WORK/openh264-$VERSION"
mkdir -p "$WORK"
if [ ! -d "$SRC" ]; then
  curl -sfL "https://github.com/cisco/openh264/archive/refs/tags/v$VERSION.tar.gz" -o "$WORK/openh264.tar.gz"
  got="$(sha256sum "$WORK/openh264.tar.gz" | cut -d' ' -f1)"
  [ "$got" = "$SHA256" ] || { echo "openh264 checksum: got $got, want $SHA256" >&2; exit 1; }
  mkdir -p "$SRC.tmp"
  tar -C "$SRC.tmp" --strip-components=1 -xzf "$WORK/openh264.tar.gz"
  mv "$SRC.tmp" "$SRC"
  rm -f "$WORK/openh264.tar.gz"
fi
# instantos-c++ is instantos-cc under another name.
ln -sf "$ROOT/tools/ladybird-port/instantos-cc" "$WORK/instantos-cc"
ln -sf "$ROOT/tools/ladybird-port/instantos-cc" "$WORK/instantos-c++"
cd "$SRC"
make clean > /dev/null 2>&1 || true
# The static library only (the shared one and the console programs link
# against libstdc++ by name).
make -j"$(nproc)" OS=linux ARCH=x86_64 USE_ASM=Yes BUILDTYPE=Release \
  CC="$WORK/instantos-cc" CXX="$WORK/instantos-c++" AR=llvm-ar \
  CFLAGS_OPT="-O2 -fPIC" CFLAGS="-fPIC" \
  libopenh264.a > "$WORK/build.log" 2>&1 || { tail -30 "$WORK/build.log"; exit 1; }
mkdir -p "$MLIBC_ROOT/include/wels" "$MLIBC_ROOT/lib/pkgconfig"
cp codec/api/wels/*.h "$MLIBC_ROOT/include/wels/"
cp libopenh264.a "$MLIBC_ROOT/lib/libopenh264.a"
cat > "$MLIBC_ROOT/lib/pkgconfig/openh264.pc" <<PC
prefix=$MLIBC_ROOT
libdir=\${prefix}/lib
includedir=\${prefix}/include

Name: OpenH264
Description: OpenH264 is a codec library which supports H.264 encoding and decoding
Version: $VERSION
Libs: -L\${libdir} -lopenh264
Libs.private: -l:libc++.a -l:libc++abi.a -l:libunwind.a -lm -lpthread
Cflags: -I\${includedir}
PC
printf 'OpenH264 %s in %s/lib/libopenh264.a\n' "$VERSION" "$MLIBC_ROOT"
