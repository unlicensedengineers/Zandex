#!/usr/bin/env bash
# Cross-build Lua for InstantOS against the mlibc sysroot: the `lua`
# interpreter and `luac` (dynamically linked mlibc PIEs; lua exports its API
# and loads C modules with dlopen), the static liblua.a and the headers.
#
# Nothing goes into the sysroot or the initrd: the result is a Store item,
# build/lua/item (meta + files/, a "package", so it unpacks into /usr or
# ~/.local), which tools/store/publish.py takes on the store's server.
# With readline and ncurses in the sysroot (tools/build-ncurses.sh) lua's prompt
# edits lines and keeps a history (both linked in statically); without them it
# reads plain lines. LUA_ITEM_REVISION marks a new build of the same Lua for
# the Store ("5.4.8-2"), which only offers an update when the version differs.
#
# Prerequisites: tools/build-mlibc.sh
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
MLIBC_ROOT="${MLIBC_ROOT:-$BUILD_DIR/mlibc-root}"
LUA_VERSION="${LUA_VERSION:-5.4.8}"
LUA_SHA256="${LUA_SHA256:-4f18ddae154e793e46eeab727c59ef1c0c0c2b744e7b94219710d76f530629ae}"
LUA_ITEM_REVISION="${LUA_ITEM_REVISION:-2}"
LUA_URL="${LUA_URL:-https://www.lua.org/ftp/lua-${LUA_VERSION}.tar.gz}"
WORK_DIR="${WORK_DIR:-$HOME/lua-port}"
SRC_DIR="$WORK_DIR/lua-$LUA_VERSION"
OBJ_DIR="$WORK_DIR/build"
OUT_DIR="${OUT_DIR:-$BUILD_DIR/lua}"
CC="${CC:-clang}"
AR="${AR:-llvm-ar}"
STRIP="${STRIP:-llvm-strip}"

if [ ! -f "$MLIBC_ROOT/lib/crt1.o" ] || [ ! -f "$MLIBC_ROOT/lib/libc.so" ]; then
  printf 'mlibc sysroot missing (%s); run tools/build-mlibc.sh first\n' "$MLIBC_ROOT" >&2
  exit 2
fi

mkdir -p "$WORK_DIR"
if [ ! -f "$WORK_DIR/lua-$LUA_VERSION.tar.gz" ]; then
  printf 'fetching %s\n' "$LUA_URL"
  curl -fsSL "$LUA_URL" -o "$WORK_DIR/lua-$LUA_VERSION.tar.gz"
fi
echo "$LUA_SHA256  $WORK_DIR/lua-$LUA_VERSION.tar.gz" | sha256sum -c --quiet - || {
  echo "lua-$LUA_VERSION.tar.gz does not have the pinned checksum: not building it" >&2; exit 1; }
rm -rf "$SRC_DIR"
tar -C "$WORK_DIR" -xf "$WORK_DIR/lua-$LUA_VERSION.tar.gz"

# Modules live under /usr (where the Store puts packages), not /usr/local.
sed -i 's|^#define LUA_ROOT\t"/usr/local/"|#define LUA_ROOT\t"/usr/"|' "$SRC_DIR/src/luaconf.h"
grep -q '^#define LUA_ROOT."/usr/"' "$SRC_DIR/src/luaconf.h" || { echo "luaconf.h: LUA_ROOT not found" >&2; exit 1; }

CFLAGS="--target=x86_64-unknown-elf -ffreestanding -fPIE -fno-stack-protector -O2 -Wall \
  -nostdlibinc -isystem $MLIBC_ROOT/include -D_GNU_SOURCE -DLUA_COMPAT_5_3 -DLUA_USE_POSIX -DLUA_USE_DLOPEN"
LDFLAGS="--target=x86_64-unknown-elf -pie -nostdlib -fuse-ld=lld -L$MLIBC_ROOT/lib \
  -Wl,--dynamic-linker,/lib/mlibc/ld-instantos.so -Wl,-rpath,/lib/mlibc"

READLINE_LIBS=""
if [ -f "$MLIBC_ROOT/lib/libreadline.a" ] && [ -f "$MLIBC_ROOT/lib/libncursesw.a" ] && [ "${LUA_READLINE:-1}" = 1 ]; then
  CFLAGS="$CFLAGS -DLUA_USE_READLINE"
  READLINE_LIBS="-l:libreadline.a -l:libncursesw.a"
fi

rm -rf "$OBJ_DIR"; mkdir -p "$OBJ_DIR"
LIB_OBJS=()
for src in "$SRC_DIR"/src/*.c; do
  name="$(basename "$src" .c)"
  $CC $CFLAGS -c "$src" -o "$OBJ_DIR/$name.o" &
  case "$name" in lua|luac) ;; *) LIB_OBJS+=("$OBJ_DIR/$name.o") ;; esac
done
wait
for src in "$SRC_DIR"/src/*.c; do [ -f "$OBJ_DIR/$(basename "$src" .c).o" ] || { echo "compile failed: $src" >&2; exit 1; }; done

rm -f "$OBJ_DIR/liblua.a"
"$AR" rcs "$OBJ_DIR/liblua.a" "${LIB_OBJS[@]}"
# -E: C modules resolve lua_* against the interpreter itself.
$CC $LDFLAGS -Wl,-E "$MLIBC_ROOT/lib/crt1.o" "$OBJ_DIR/lua.o" "$OBJ_DIR/liblua.a" $READLINE_LIBS -lm -ldl -lc -o "$OBJ_DIR/lua"
$CC $LDFLAGS "$MLIBC_ROOT/lib/crt1.o" "$OBJ_DIR/luac.o" "$OBJ_DIR/liblua.a" -lm -ldl -lc -o "$OBJ_DIR/luac"
"$STRIP" "$OBJ_DIR/lua" "$OBJ_DIR/luac"

# The Store item.
ITEM="$OUT_DIR/item"
FILES="$ITEM/files"
rm -rf "$OUT_DIR"
mkdir -p "$FILES/bin" "$FILES/lib/pkgconfig" "$FILES/include" "$FILES/share/lua/5.4" "$FILES/lib/lua/5.4" \
         "$FILES/share/man/man1" "$FILES/share/doc/lua"
cp "$OBJ_DIR/lua" "$OBJ_DIR/luac" "$FILES/bin/"
chmod 755 "$FILES/bin/lua" "$FILES/bin/luac"
cp "$OBJ_DIR/liblua.a" "$FILES/lib/"
for h in lua.h luaconf.h lualib.h lauxlib.h lua.hpp; do cp "$SRC_DIR/src/$h" "$FILES/include/"; done
cp "$SRC_DIR/doc/lua.1" "$SRC_DIR/doc/luac.1" "$FILES/share/man/man1/"
cp "$SRC_DIR/doc/readme.html" "$SRC_DIR/doc/manual.html" "$SRC_DIR/doc/contents.html" "$FILES/share/doc/lua/" 2>/dev/null || true
# publish.py packs no empty folders' worth of meaning; keep the module folders with a note.
echo "Lua modules (.lua) installed for everyone go here." > "$FILES/share/lua/5.4/README"
echo "C modules (.so) for Lua go here." > "$FILES/lib/lua/5.4/README"
cat > "$FILES/lib/pkgconfig/lua.pc" <<EOF
prefix=/usr
libdir=\${prefix}/lib
includedir=\${prefix}/include

Name: Lua
Description: An extensible extension language
Version: $LUA_VERSION
Libs: -L\${libdir} -llua -lm -ldl
Cflags: -I\${includedir}
EOF
ITEM_VERSION="$LUA_VERSION"
[ "$LUA_ITEM_REVISION" = 1 ] || ITEM_VERSION="$LUA_VERSION-$LUA_ITEM_REVISION"
EDITING=""
[ -z "$READLINE_LIBS" ] || EDITING=" Its prompt edits lines and keeps a history (GNU Readline)."
cat > "$ITEM/meta" <<EOF
kind=package
name=Lua
version=$ITEM_VERSION
summary=A small, fast scripting language
description=The Lua $LUA_VERSION interpreter (lua) and compiler (luac) for the terminal, with the headers and liblua.a for embedding Lua in C programs. Loads C modules from lib/lua/5.4.$EDITING
category=Languages
publisher=PUC-Rio
license=MIT
icon=code
tone=blue
EOF

printf 'Lua built: %s\n' "$ITEM"
ls -l "$FILES/bin" "$FILES/lib/liblua.a"
