#!/usr/bin/env bash
# Cross-build CPython for Zandex as a Store item (plans/ports.md step 2):
# build/python/item, a "package" (unpacked into /usr or ~/.local) with
# python3.13 (python3, python), pip3/pip and the standard library, the
# extension modules as shared objects in lib/python3.13/lib-dynload.
#
# Python finds its library relative to its own executable (getpath), so the
# same files work under /usr and ~/.local. Built with
# tools/ladybird-port/instantos-cc (clang for "Linux" with mlibc), with:
#   ssl, hashlib   the system's OpenSSL 3 (/lib/mlibc/libssl.so.3)
#   sqlite3        libsqlite3.a (tools/build-term-tools.sh, ONLY=sqlite)
#   zlib, bz2, lzma, ctypes (libffi), readline, curses: static from the sysroot;
#                  bzip2, xz (liblzma) and libffi are built here into it.
# pip comes from ensurepip's bundled wheel, unpacked into site-packages.
#
# Needs a build python of the same version: it is built here first for the
# host (~/python-port/host). Trees in WORK_DIR (~/python-port).
#
# Prerequisites: tools/build-mlibc.sh, tools/build-openssl.sh, tools/build-zlib.sh,
# tools/build-ncurses.sh, ONLY=sqlite tools/build-term-tools.sh.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
export MLIBC_ROOT="${MLIBC_ROOT:-$BUILD_DIR/mlibc-root}"
WORK_DIR="${WORK_DIR:-$HOME/python-port}"
OUT_DIR="${OUT_DIR:-$BUILD_DIR/python}"
CC="$ROOT/tools/ladybird-port/instantos-cc"
JOBS="${JOBS:-$(nproc)}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
export AR=llvm-ar RANLIB=llvm-ranlib STRIP=llvm-strip

PY_VERSION=3.13.18        PY_SHA256=abb0102e6d4ae027509bcb82327d9dd85515b44a3ba8ad538cfc5e9847029f68
PY_ITEM_REVISION="${PY_ITEM_REVISION:-1}"
FFI_VERSION=3.5.2         FFI_SHA256=f3a3082a23b37c293a4fcd1053147b371f2ff91fa7ea1b2a52e335676bac82dc
BZIP2_VERSION=1.0.8       BZIP2_SHA256=ab5a03176ee106d3f0fa90e381da478ddae405918153cca248e682cd0c4a2269
XZ_VERSION=5.8.2          XZ_SHA256=ce09c50a5962786b83e5da389c90dd2c15ecd0980a258dd01f70f9e7ce58a8f1
PYV="${PY_VERSION%.*}"    # 3.13

for f in lib/crt1.o lib/libc.so lib/libssl.so include/openssl/ssl.h lib/libz.a include/zlib.h \
         lib/libsqlite3.a include/sqlite3.h lib/libncursesw.a lib/libreadline.a; do
  [ -f "$MLIBC_ROOT/$f" ] || { printf '%s missing from the sysroot; see the prerequisites\n' "$f" >&2; exit 2; }
done

mkdir -p "$WORK_DIR"
fetch() { # URL FILE SHA256
  [ -s "$WORK_DIR/$2" ] || { printf 'fetching %s\n' "$1"; curl -fsSL "$1" -o "$WORK_DIR/$2"; }
  echo "$3  $WORK_DIR/$2" | sha256sum -c --quiet - || { echo "$2 does not have the pinned checksum: not building it" >&2; exit 1; }
}
unpack() { rm -rf "$WORK_DIR/$2"; tar -C "$WORK_DIR" -xf "$WORK_DIR/$1"; }
CONF=(--host=x86_64-unknown-linux-musl --build=x86_64-linux-gnu --prefix=/usr)

# --- static libraries into the sysroot -------------------------------------
build_libffi() {
  fetch "https://github.com/libffi/libffi/releases/download/v$FFI_VERSION/libffi-$FFI_VERSION.tar.gz" "libffi-$FFI_VERSION.tar.gz" "$FFI_SHA256"
  unpack "libffi-$FFI_VERSION.tar.gz" "libffi-$FFI_VERSION"
  cd "$WORK_DIR/libffi-$FFI_VERSION"
  CC="$CC" CFLAGS="-O2 -g0 -fPIC" ./configure "${CONF[@]}" --disable-shared --enable-static --disable-docs \
    --disable-multi-os-directory --disable-exec-static-tramp
  make -j"$JOBS"
  make DESTDIR="$WORK_DIR/stage-ffi" install
  cp "$WORK_DIR/stage-ffi/usr/lib/libffi.a" "$MLIBC_ROOT/lib/"
  cp "$WORK_DIR/stage-ffi/usr/include/"ffi*.h "$MLIBC_ROOT/include/"
}
build_bzip2() {
  fetch "https://sourceware.org/pub/bzip2/bzip2-$BZIP2_VERSION.tar.gz" "bzip2-$BZIP2_VERSION.tar.gz" "$BZIP2_SHA256"
  unpack "bzip2-$BZIP2_VERSION.tar.gz" "bzip2-$BZIP2_VERSION"
  cd "$WORK_DIR/bzip2-$BZIP2_VERSION"
  local o=()
  for s in blocksort huffman crctable randtable compress decompress bzlib; do
    "$CC" -O2 -g0 -fPIC -D_FILE_OFFSET_BITS=64 -c "$s.c" -o "$s.o"; o+=("$s.o")
  done
  "$AR" rcs libbz2.a "${o[@]}"
  cp libbz2.a "$MLIBC_ROOT/lib/"; cp bzlib.h "$MLIBC_ROOT/include/"
}
build_xz() {
  fetch "https://github.com/tukaani-project/xz/releases/download/v$XZ_VERSION/xz-$XZ_VERSION.tar.gz" "xz-$XZ_VERSION.tar.gz" "$XZ_SHA256"
  unpack "xz-$XZ_VERSION.tar.gz" "xz-$XZ_VERSION"
  cd "$WORK_DIR/xz-$XZ_VERSION"
  CC="$CC" CFLAGS="-O2 -g0 -fPIC" ./configure "${CONF[@]}" --disable-shared --enable-static --disable-nls \
    --disable-xz --disable-xzdec --disable-lzmadec --disable-lzmainfo --disable-lzma-links --disable-scripts \
    --disable-doc --disable-threads
  make -j"$JOBS" -C src/liblzma
  make DESTDIR="$WORK_DIR/stage-xz" -C src/liblzma install
  cp "$WORK_DIR/stage-xz/usr/lib/liblzma.a" "$MLIBC_ROOT/lib/"
  rm -rf "$MLIBC_ROOT/include/lzma"; cp -r "$WORK_DIR/stage-xz/usr/include/lzma" "$WORK_DIR/stage-xz/usr/include/lzma.h" "$MLIBC_ROOT/include/"
}
[ -f "$MLIBC_ROOT/lib/libffi.a" ]  || build_libffi
[ -f "$MLIBC_ROOT/lib/libbz2.a" ]  || build_bzip2
[ -f "$MLIBC_ROOT/lib/liblzma.a" ] || build_xz

# --- the build python --------------------------------------------------------
fetch "https://www.python.org/ftp/python/$PY_VERSION/Python-$PY_VERSION.tar.xz" "Python-$PY_VERSION.tar.xz" "$PY_SHA256"
HOST_PY="$WORK_DIR/host/bin/python$PYV"
if [ ! -x "$HOST_PY" ] || [ "$("$HOST_PY" -c 'import platform; print(platform.python_version())')" != "$PY_VERSION" ]; then
  unpack "Python-$PY_VERSION.tar.xz" "Python-$PY_VERSION"
  rm -rf "$WORK_DIR/build-host"; mkdir -p "$WORK_DIR/build-host"; cd "$WORK_DIR/build-host"
  "$WORK_DIR/Python-$PY_VERSION/configure" --prefix="$WORK_DIR/host" --disable-test-modules > configure.out
  make -j"$JOBS" > make.out
  make install > install.out
fi

# --- CPython for Zandex ------------------------------------------------------
unpack "Python-$PY_VERSION.tar.xz" "Python-$PY_VERSION"
SRC="$WORK_DIR/Python-$PY_VERSION"
for p in "$ROOT"/tools/python-port/*.patch; do [ -f "$p" ] && patch -d "$SRC" -p1 --quiet < "$p"; done
OBJ="$WORK_DIR/build-zandex"
rm -rf "$OBJ"; mkdir -p "$OBJ"; cd "$OBJ"
cp "$ROOT/tools/python-port/config.site" config.site
S="$MLIBC_ROOT"
CONFIG_SITE="$OBJ/config.site" \
CC="$CC" CXX="$ROOT/tools/ladybird-port/instantos-c++" CFLAGS="-O2 -g0" LDFLAGS="" \
  LIBFFI_CFLAGS=" " LIBFFI_LIBS="-l:libffi.a" \
  LIBSQLITE3_CFLAGS=" " LIBSQLITE3_LIBS="-l:libsqlite3.a -lm" \
  ZLIB_CFLAGS=" " ZLIB_LIBS="-l:libz.a" \
  BZIP2_CFLAGS=" " BZIP2_LIBS="-l:libbz2.a" \
  LIBLZMA_CFLAGS=" " LIBLZMA_LIBS="-l:liblzma.a" \
  LIBREADLINE_CFLAGS=" " LIBREADLINE_LIBS="-l:libreadline.a -l:libncursesw.a" \
  CURSES_CFLAGS="-D_XOPEN_SOURCE_EXTENDED=1" CURSES_LIBS="-l:libncursesw.a" \
  PANEL_CFLAGS=" " PANEL_LIBS="-l:libpanelw.a" \
  LIBUUID_CFLAGS="" LIBUUID_LIBS="" \
  "$SRC/configure" "${CONF[@]}" --with-build-python="$HOST_PY" \
    --with-openssl="$S" --with-ssl-default-suites=openssl --with-readline=readline \
    --without-ensurepip --enable-ipv6 --disable-test-modules --with-computed-gotos \
    --without-static-libpython --with-tzpath=/usr/share/zoneinfo
make -j"$JOBS"
STAGE="$WORK_DIR/stage-python"
rm -rf "$STAGE"
make DESTDIR="$STAGE" install

# --- the Store item ------------------------------------------------------------
ITEM="$OUT_DIR/item"; FILES="$ITEM/files"
rm -rf "$OUT_DIR"; mkdir -p "$FILES"
cp -a "$STAGE/usr/." "$FILES/"
# what nobody runs on Zandex: the test suite stays (python -m test), the rest goes
rm -rf "$FILES/lib/python$PYV/idlelib" "$FILES/lib/python$PYV/tkinter" "$FILES/lib/python$PYV/turtledemo" \
       "$FILES/lib/python$PYV/turtle.py" "$FILES/bin/idle3"* "$FILES/share/man/man1/python3.1" 2>/dev/null || true
find "$FILES" -name __pycache__ -type d -prune -exec rm -rf {} +
# pip from the wheel ensurepip carries
wheel=$(ls "$SRC/Lib/ensurepip/_bundled/"pip-*.whl | head -1)
SP="$FILES/lib/python$PYV/site-packages"
mkdir -p "$SP"; (cd "$SP" && "$HOST_PY" -m zipfile -e "$wheel" .)
for n in pip pip3 "pip$PYV"; do
  cat > "$FILES/bin/$n" <<EOF
#!/bin/sh
# pip for the python beside this script
exec "\$(dirname "\$0")/python$PYV" -m pip "\$@"
EOF
done
ln -sf "python$PYV" "$FILES/bin/python"
# byte-compile once for the target's layout (with the host python of the same version)
"$HOST_PY" -m compileall -q -j "$JOBS" -d "/usr/lib/python$PYV" "$FILES/lib/python$PYV" > /dev/null || true

find "$FILES" -type d -exec chmod 755 {} +; find "$FILES" -type f -exec chmod 644 {} +
chmod 755 "$FILES/bin/"*
find "$FILES/lib/python$PYV/lib-dynload" -name '*.so' -exec chmod 755 {} +
"$STRIP" --strip-unneeded "$FILES/bin/python$PYV" "$FILES/lib/python$PYV/lib-dynload/"*.so 2>/dev/null || true

ITEM_VERSION="$PY_VERSION"
[ "$PY_ITEM_REVISION" = 1 ] || ITEM_VERSION="$PY_VERSION-$PY_ITEM_REVISION"
cat > "$ITEM/meta" <<EOF
kind=package
name=Python
version=$ITEM_VERSION
summary=The Python programming language, with pip
description=Python $PY_VERSION for the terminal: the interpreter with its prompt (line editing and history), the standard library with ssl and https, sqlite3, zlib, bz2, lzma, ctypes and curses, and pip to get packages from PyPI. Not in it: tkinter and IDLE.
category=Languages
publisher=Python Software Foundation
license=PSF-2.0
icon=code
tone=blue
EOF
printf 'python: %s, %s\n' "$(du -sh "$FILES" | cut -f1)" "$ITEM"
