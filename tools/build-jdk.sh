#!/usr/bin/env bash
# OpenJDK 21 (or 25) for Zandex (plans/java.md step 1), built on hippo: the jdk21u-dev
# tag below, cross-compiled by OpenJDK's own configure and make with the
# Ladybird port's instantos-cc (clang 20 as a musl compiler over mlibc), the
# host's JDK 21 as boot and build JDK (apt: openjdk-21-jdk-headless; also
# autoconf, zip, unzip, file). Headless (no AWT windows), HotSpot server VM,
# no ALSA (javax.sound finds no devices). Source fixes: tools/jdk-port/patch-jdk.py.
#
#   tools/build-jdk.sh          -> $WORK/build/images/jdk (tools/jdk-port/make-item.sh: the Store item)
#   JDK=21|25 (default 21; 25 for Minecraft 26.x, from jdk25u in ~/jdk25-port,
#   boot JDK openjdk-25-jdk-headless)  WORK=...  JOBS=N  RECONF=1 (configure again)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
JDK="${JDK:-21}"
case "$JDK" in
  21) DEF_WORK="$HOME/jdk-port"; DEF_TAG=jdk-21.0.13-ga; REPO=jdk21u-dev ;;
  25) DEF_WORK="$HOME/jdk25-port"; DEF_TAG=jdk-25.0.5-ga; REPO=jdk25u ;;
  *) echo "JDK=21 or 25" >&2; exit 2 ;;
esac
WORK="${WORK:-$DEF_WORK}"
TAG="${JDK_TAG:-$DEF_TAG}"
SRC="$WORK/jdk${JDK}u"
OUT="$WORK/build"
T="$ROOT/tools/ladybird-port"
BOOT="${BOOT_JDK:-/usr/lib/jvm/java-$JDK-openjdk-amd64}"
export PATH="/usr/lib/llvm-20/bin:$PATH"

[ -x "$BOOT/bin/javac" ] || { echo "no boot JDK at $BOOT (apt install openjdk-$JDK-jdk-headless)" >&2; exit 2; }
[ -f "$ROOT/build/mlibc-root/lib/libc.so" ] || { echo "mlibc is not built (tools/build-mlibc.sh)" >&2; exit 2; }
mkdir -p "$WORK"
if [ ! -d "$SRC" ]; then
  git clone -q --depth 1 --branch "$TAG" https://github.com/openjdk/$REPO.git "$SRC"
fi
python3 "$ROOT/tools/jdk-port/patch-jdk.py" "$SRC"

# CUPS: only its headers (printing dlopens libcups, which Zandex lacks, and
# then has no printers), copied alone so no other host header comes along.
if [ ! -f "$WORK/cups-include/cups/cups.h" ]; then
  [ -f /usr/include/cups/cups.h ] || { echo "no cups headers (apt install libcups2-dev)" >&2; exit 2; }
  mkdir -p "$WORK/cups-include"
  cp -r /usr/include/cups "$WORK/cups-include/"
fi
# fontconfig likewise: the JDK dlopens libfontconfig.so.1.
if [ ! -f "$WORK/fontconfig-include/fontconfig/fontconfig.h" ]; then
  [ -f /usr/include/fontconfig/fontconfig.h ] || { echo "no fontconfig headers (apt install libfontconfig1-dev)" >&2; exit 2; }
  mkdir -p "$WORK/fontconfig-include"
  cp -r /usr/include/fontconfig "$WORK/fontconfig-include/"
fi
# X11: headless libawt still includes a few X11 headers; nothing links to X.
if [ ! -f "$WORK/x11-include/X11/Xlib.h" ]; then
  [ -f /usr/include/X11/extensions/Xrender.h ] || { echo "no X11 headers (apt install libx11-dev libxext-dev libxrender-dev libxrandr-dev libxtst-dev libxt-dev libxi-dev)" >&2; exit 2; }
  mkdir -p "$WORK/x11-include" "$WORK/x11-lib"
  cp -r /usr/include/X11 "$WORK/x11-include/"
fi
# Linux's UAPI headers (linux/elf-em.h ...), after mlibc's and the port's own
# (-idirafter), as the Chromium port has them.
if [ ! -f "$WORK/kernel-headers/linux/elf-em.h" ]; then
  mkdir -p "$WORK/kernel-headers"
  cp -r /usr/include/linux /usr/include/asm-generic "$WORK/kernel-headers/"
  cp -r /usr/include/x86_64-linux-gnu/asm "$WORK/kernel-headers/"
fi

if [ ! -f "$OUT/spec.gmk" ] || [ "${RECONF:-0}" = 1 ]; then
  mkdir -p "$OUT"
  (cd "$OUT" && ZANDEX_NO_ALSA=1 bash "$SRC/configure" \
    --openjdk-target=x86_64-unknown-linux-musl --with-toolchain-type=clang \
    CC="$T/instantos-cc" CXX="$T/instantos-c++" BUILD_CC=clang BUILD_CXX=clang++ \
    AR=llvm-ar NM=llvm-nm OBJCOPY=llvm-objcopy STRIP=llvm-strip \
    --with-boot-jdk="$BOOT" --with-build-jdk="$BOOT" \
    --enable-headless-only --with-jvm-variants=server --disable-warnings-as-errors \
    --with-native-debug-symbols=none \
    --with-zlib=bundled --with-libjpeg=bundled --with-giflib=bundled --with-libpng=bundled \
    --with-lcms=bundled --with-freetype=bundled --with-cups-include="$WORK/cups-include" \
    --with-fontconfig-include="$WORK/fontconfig-include" \
    --x-includes="$WORK/x11-include" --x-libraries="$WORK/x11-lib" \
    --with-extra-cflags="-idirafter $WORK/kernel-headers -include $ROOT/tools/jdk-port/lfs64.h" \
    --with-extra-cxxflags="-idirafter $WORK/kernel-headers -include $ROOT/tools/jdk-port/lfs64.h" \
    --with-extra-ldflags="-Wl,--undefined-version" \
    --with-vendor-name=Zandex --with-version-opt=zandex)
fi
make -C "$OUT" JOBS="${JOBS:-6}" images
echo "OpenJDK: $OUT/images/jdk"
