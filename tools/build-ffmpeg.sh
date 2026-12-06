#!/usr/bin/env bash
# Cross-build FFmpeg as InstantOS's system FFmpeg: shared libavcodec,
# libavformat, libavutil, libswscale and libswresample for mlibc with the
# H.264 and H.265 decoders and their Vulkan Video hwaccels (Mesa's anv decodes
# on the HD 530's video engine), the H.264 (OpenH264) and AAC encoders and the
# MP4 muxer for the screen recorder (/bin/screenrec), plus the ffmpeg command.
#
# Ladybird takes H.264/H.265 from a system libavcodec.so.N (SystemFFmpeg.cpp:
# dlopen, majors 60-63); its own FFmpeg (vcpkg, "ladybird-components") leaves
# them out. The version is Ladybird's vcpkg one (9.0.2, the same GitHub archive
# and checksum) with its Vulkan decode fix (tools/ffmpeg-port/*.patch); built
# with the Ladybird port's compiler (tools/ladybird-port/instantos-cc), like the
# Vulkan loader, against the Vulkan headers of tools/build-vulkan-loader.sh.
# FFmpeg opens libvulkan.so.1 itself at run time.
#
# Checks (on the PC; QEMU has no video engine):
#   ffmpeg -hwaccel vulkan -i clip.mp4 -f framemd5 -   (against the same
#   without -hwaccel: every frame's MD5 must match)
#
# Out: build/ffmpeg/{lib*.so.N,ffmpeg}, stripped, which CMake bundles in
# /lib/mlibc and /bin (rerun cmake). Trees in WSL (~/ffmpeg-port, FFMPEG_WORK).
# Needs tools/build-mlibc.sh, tools/build-libdrm.sh, tools/build-vulkan-loader.sh,
# tools/build-openh264.sh.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export MLIBC_ROOT="${MLIBC_ROOT:-$ROOT/build/mlibc-root}"
OUT="${FFMPEG_OUT:-$ROOT/build/ffmpeg}"
WORK="${FFMPEG_WORK:-$HOME/ffmpeg-port}"
VERSION="${FFMPEG_VERSION:-9.0.2}"
SHA512=21bf3fbcdfd2f41ea6edeab40433fecfe362b09ecaa177a652471b54f9357011b4f74dab18245ab1c26f1a473b94205490baecb42289afd2effd603cd0b22b59
VK_HEADERS="${VK_HEADERS:-$HOME/vulkan-port/headers/include}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
PORT_DIR="$ROOT/tools/ladybird-port"
[ -f "$MLIBC_ROOT/lib/libc.so" ] || { echo "missing $MLIBC_ROOT/lib/libc.so; run tools/build-mlibc.sh" >&2; exit 2; }
[ -f "$MLIBC_ROOT/lib/libdrm.a" ] || { echo "missing libdrm; run tools/build-libdrm.sh" >&2; exit 2; }
[ -f "$VK_HEADERS/vulkan/vulkan_core.h" ] || { echo "missing Vulkan headers; run tools/build-vulkan-loader.sh" >&2; exit 2; }
[ -f "$MLIBC_ROOT/lib/libopenh264.a" ] || { echo "missing libopenh264; run tools/build-openh264.sh" >&2; exit 2; }
command -v nasm > /dev/null || { echo "nasm is needed" >&2; exit 2; }

SRC="$WORK/FFmpeg-n$VERSION"
mkdir -p "$WORK" "$OUT"
if [ ! -d "$SRC" ]; then
  curl -sfL "https://github.com/FFmpeg/FFmpeg/archive/n$VERSION.tar.gz" -o "$WORK/ffmpeg.tar.gz"
  echo "$SHA512  $WORK/ffmpeg.tar.gz" | sha512sum -c --quiet
  mkdir -p "$SRC.tmp"
  tar -C "$SRC.tmp" --strip-components=1 -xzf "$WORK/ffmpeg.tar.gz"
  for p in "$ROOT"/tools/ffmpeg-port/*.patch; do
    patch -d "$SRC.tmp" -p1 --quiet < "$p"
  done
  mv "$SRC.tmp" "$SRC"
  rm -f "$WORK/ffmpeg.tar.gz"
fi

BUILD="$WORK/build"
STAGE="$WORK/stage"
rm -rf "$BUILD" "$STAGE"
mkdir -p "$BUILD"
cd "$BUILD"
# -I before instantos-cc's sysroot (whose vulkan/ is Mesa's older one).
PKG_CONFIG_LIBDIR="$MLIBC_ROOT/lib/pkgconfig" PKG_CONFIG_PATH= \
"$SRC/configure" --prefix=/usr --libdir=/lib/mlibc --shlibdir=/lib/mlibc \
  --enable-cross-compile --target-os=linux --arch=x86_64 \
  --cc="$PORT_DIR/instantos-cc" --cxx="$PORT_DIR/instantos-c++" --ld="$PORT_DIR/instantos-cc" \
  --nm=llvm-nm --ar=llvm-ar --ranlib=llvm-ranlib --strip=llvm-strip --pkg-config=pkg-config \
  --host-cc=cc --x86asmexe=nasm --pkg-config-flags=--static \
  --extra-cflags="-I$VK_HEADERS -O2" \
  --enable-shared --disable-static --enable-pic --disable-doc --disable-debug \
  --disable-autodetect --disable-network --disable-everything \
  --disable-ffplay --disable-ffprobe --enable-ffmpeg \
  --enable-swscale --enable-swresample \
  --enable-decoder=h264,hevc,aac,opus,mp3float \
  --enable-parser=h264,hevc,aac,opus,mpegaudio \
  --enable-demuxer=mov,matroska,h264,hevc \
  --enable-bsf=h264_mp4toannexb,hevc_mp4toannexb,extract_extradata \
  --enable-protocol=file,pipe \
  --enable-muxer=framemd5,md5,null,rawvideo,mp4 \
  --enable-encoder=rawvideo,wrapped_avframe,pcm_s16le,libopenh264,aac \
  --enable-libopenh264 \
  --enable-filter=buffer,buffersink,abuffer,abuffersink,format,aformat,null,anull,scale,hwdownload,aresample \
  --enable-vulkan --enable-libdrm --enable-hwaccel=h264_vulkan,hevc_vulkan \
  > "$WORK/configure.log" 2>&1 || { tail -30 "$WORK/configure.log"; cat ffbuild/config.log | tail -40; exit 1; }
grep -q '^#define CONFIG_H264_VULKAN_HWACCEL 1' config_components.h || { echo "h264_vulkan was not enabled" >&2; exit 1; }
grep -q '^#define CONFIG_HEVC_VULKAN_HWACCEL 1' config_components.h || { echo "hevc_vulkan was not enabled" >&2; exit 1; }
grep -q '^#define CONFIG_LIBOPENH264_ENCODER 1' config_components.h || { echo "libopenh264 was not enabled" >&2; exit 1; }
grep -q '^#define CONFIG_MP4_MUXER 1' config_components.h || { echo "the mp4 muxer was not enabled" >&2; exit 1; }
make -j"$(nproc)" > "$WORK/build.log" 2>&1 || { tail -40 "$WORK/build.log"; exit 1; }
make install DESTDIR="$STAGE" > /dev/null

rm -f "$OUT"/lib*.so* "$OUT/ffmpeg"
for lib in "$STAGE"/lib/mlibc/lib*.so.*; do
  [ -L "$lib" ] && continue
  base="$(basename "$lib")"
  # The SONAME (libavcodec.so.62), which is the name the loader and Ladybird ask for.
  soname="$(llvm-readelf -d "$lib" | sed -n 's/.*Library soname: \[\(.*\)\]/\1/p')"
  llvm-strip --strip-unneeded -o "$OUT/${soname:-$base}" "$lib"
done
llvm-strip -o "$OUT/ffmpeg" "$STAGE/usr/bin/ffmpeg"
# The headers, for programs built against it (screenrec).
rm -rf "$OUT/include"
cp -r "$STAGE/usr/include" "$OUT/include"
ls -la "$OUT"
printf 'FFmpeg %s (h264/hevc with Vulkan Video) in %s (rerun cmake to bundle it)\n' "$VERSION" "$OUT"
