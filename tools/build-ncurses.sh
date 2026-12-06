#!/usr/bin/env bash
# Cross-build ncurses (wide-character, static) and GNU readline against the
# InstantOS mlibc sysroot.
#
# Both go two places:
#  - the sysroot (build/mlibc-root: lib/libncursesw.a, libpanelw.a, libmenuw.a,
#    libformw.a, libreadline.a, libhistory.a, the headers, .pc files), like
#    zlib and OpenSSL, so later ports (Lua's prompt, nano, less) link them;
#  - Store items for people compiling on the PC: build/ncurses/item (also the
#    programs clear, reset, tput, tset, tic, infocmp, toe, tabs and a terminfo
#    database of the usual terminals in share/terminfo) and build/readline/item
#    (depends on ncurses). "package" items: /usr or ~/.local.
#
# The terminfo entries are compiled by the host's tic (ncurses-bin); xterm,
# xterm-256color, vt100, linux and dumb are also built into the library, so a
# program linked with it works without the database. libncurses.a, libcurses.a
# and libtinfo.a are one-line linker scripts naming libncursesw.a.
#
# Prerequisites: tools/build-mlibc.sh; tic and infocmp on the host. The trees
# are kept in WSL (~/ncurses-port). ONLY=ncurses|readline builds one.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
MLIBC_ROOT="${MLIBC_ROOT:-$BUILD_DIR/mlibc-root}"
NCURSES_VERSION="${NCURSES_VERSION:-6.6}"
NCURSES_SHA256="${NCURSES_SHA256:-355b4cbbed880b0381a04c46617b7656e362585d52e9cf84a67e2009b749ff11}"
READLINE_VERSION="${READLINE_VERSION:-8.3}"
READLINE_SHA256="${READLINE_SHA256:-fe5383204467828cd495ee8d1d3c037a7eba1389c22bc6a041f627976f9061cc}"
WORK_DIR="${WORK_DIR:-$HOME/ncurses-port}"
CC="${CC:-clang}"
AR="${AR:-llvm-ar}"
RANLIB="${RANLIB:-llvm-ranlib}"
STRIP="${STRIP:-llvm-strip}"
ONLY="${ONLY:-}"

if [ ! -f "$MLIBC_ROOT/lib/crt1.o" ] || [ ! -f "$MLIBC_ROOT/lib/libc.so" ]; then
  printf 'mlibc sysroot missing (%s); run tools/build-mlibc.sh first\n' "$MLIBC_ROOT" >&2
  exit 2
fi
command -v tic >/dev/null && command -v infocmp >/dev/null || { echo "the host needs tic and infocmp (ncurses-bin)" >&2; exit 2; }

fetch() { # URL FILE SHA256
  [ -f "$2" ] || { printf 'fetching %s\n' "$1"; curl -fsSL "$1" -o "$2"; }
  echo "$3  $2" | sha256sum -c --quiet - || { echo "$2 does not have the pinned checksum: not building it" >&2; exit 1; }
}

TARGET_CFLAGS="--target=x86_64-unknown-elf -ffreestanding -fPIC -fno-stack-protector -O2 -nostdlibinc -isystem $MLIBC_ROOT/include -D_GNU_SOURCE"
TARGET_LDFLAGS="--target=x86_64-unknown-elf -pie -nostdlib -fuse-ld=lld -L$MLIBC_ROOT/lib -Wl,--dynamic-linker,/lib/mlibc/ld-instantos.so -Wl,-rpath,/lib/mlibc $MLIBC_ROOT/lib/crt1.o"
mkdir -p "$WORK_DIR"

modes() { # DIR: what publish.py reads (drvfs shows every file as executable)
  find "$1" -type d -exec chmod 755 {} + ; find "$1" -type f -exec chmod 644 {} +
  [ ! -d "$1/files/bin" ] || chmod 755 "$1/files/bin"/*
}

build_ncurses() {
  local src="$WORK_DIR/ncurses-$NCURSES_VERSION" obj="$WORK_DIR/build-ncurses" stage="$WORK_DIR/stage-ncurses"
  fetch "https://ftp.gnu.org/gnu/ncurses/ncurses-$NCURSES_VERSION.tar.gz" "$WORK_DIR/ncurses-$NCURSES_VERSION.tar.gz" "$NCURSES_SHA256"
  rm -rf "$src" "$obj" "$stage"
  tar -C "$WORK_DIR" -xf "$WORK_DIR/ncurses-$NCURSES_VERSION.tar.gz"
  mkdir -p "$obj"; cd "$obj"
  # No --disable-root-environ or --disable-setuid-environ: root is an ordinary
  # user here and nothing is setuid, and with them $TERMINFO was ignored.
  CC="$CC" CFLAGS="$TARGET_CFLAGS" LDFLAGS="$TARGET_LDFLAGS" LIBS="-lc" AR="$AR" RANLIB="$RANLIB" \
  "$src/configure" --host=x86_64-unknown-elf --build=x86_64-linux-gnu --prefix=/usr \
    --with-build-cc=cc --without-shared --with-normal --without-debug --without-profile \
    --without-ada --without-cxx --without-cxx-binding --without-manpages --without-tests --without-gpm \
    --enable-widec --enable-overwrite --enable-pc-files --with-pkg-config-libdir=/usr/lib/pkgconfig \
    --with-default-terminfo-dir=/usr/share/terminfo --with-terminfo-dirs=/usr/share/terminfo \
    --with-fallbacks=xterm,xterm-256color,vt100,linux,dumb \
    --with-tic-path="$(command -v tic)" --with-infocmp-path="$(command -v infocmp)" \
    --disable-stripping
  make -j"$(nproc)"
  make DESTDIR="$stage" install

  # The sysroot: libraries, headers, .pc files (prefix rewritten to it).
  local lib
  for lib in ncursesw panelw menuw formw; do cp "$stage/usr/lib/lib$lib.a" "$MLIBC_ROOT/lib/"; done
  for lib in ncurses curses tinfo tinfow; do echo "INPUT(-lncursesw)" > "$stage/usr/lib/lib$lib.a"; cp "$stage/usr/lib/lib$lib.a" "$MLIBC_ROOT/lib/"; done
  for lib in panel menu form; do echo "INPUT(-l${lib}w)" > "$stage/usr/lib/lib$lib.a"; cp "$stage/usr/lib/lib$lib.a" "$MLIBC_ROOT/lib/"; done
  cp "$stage"/usr/include/*.h "$MLIBC_ROOT/include/"
  mkdir -p "$MLIBC_ROOT/lib/pkgconfig"
  local pc
  for pc in "$stage"/usr/lib/pkgconfig/*.pc; do
    sed "s|^prefix=/usr|prefix=$MLIBC_ROOT|" "$pc" > "$MLIBC_ROOT/lib/pkgconfig/$(basename "$pc")"
  done
  for pc in ncurses curses tinfo; do cp "$MLIBC_ROOT/lib/pkgconfig/ncursesw.pc" "$MLIBC_ROOT/lib/pkgconfig/$pc.pc"; done

  # The Store item.
  local item="$BUILD_DIR/ncurses/item" files
  files="$item/files"
  rm -rf "$BUILD_DIR/ncurses"
  mkdir -p "$files/bin" "$files/lib/pkgconfig" "$files/include" "$files/share/terminfo" "$files/share/doc/ncurses"
  local prog
  for prog in clear tput tset reset tic infocmp toe tabs; do
    cp -L "$stage/usr/bin/$prog" "$files/bin/$prog"; "$STRIP" "$files/bin/$prog"
  done
  cp "$stage"/usr/lib/*.a "$files/lib/"
  cp "$stage"/usr/include/*.h "$files/include/"
  cp "$stage"/usr/lib/pkgconfig/*.pc "$files/lib/pkgconfig/"
  for pc in ncurses curses tinfo; do cp "$files/lib/pkgconfig/ncursesw.pc" "$files/lib/pkgconfig/$pc.pc"; done
  cp "$src/COPYING" "$src/ANNOUNCE" "$files/share/doc/ncurses/"
  # The usual terminals only (the whole database is 2800 files); aliases as copies.
  local entry dir
  for entry in ansi dumb linux vt100 vt102 vt220 vt320 vt52 xterm xterm-color xterm-16color xterm-256color xterm-direct \
               xterm-mono xterm-new xterm-r6 xterm-vt220 screen screen-256color screen.xterm-256color tmux tmux-256color \
               rxvt rxvt-unicode rxvt-256color rxvt-unicode-256color putty putty-256color konsole konsole-256color \
               gnome gnome-256color vte vte-256color st st-256color alacritty kitty foot wezterm cygwin ms-terminal \
               eterm-color sun vt100-nav unknown; do
    dir="$(printf %.1s "$entry")"
    [ -e "$stage/usr/share/terminfo/$dir/$entry" ] || continue
    mkdir -p "$files/share/terminfo/$dir"
    cp -L "$stage/usr/share/terminfo/$dir/$entry" "$files/share/terminfo/$dir/$entry"
  done
  cat > "$item/meta" <<EOF
kind=package
name=ncurses
version=$NCURSES_VERSION
summary=The library full-screen terminal programs are written with
description=ncurses $NCURSES_VERSION: the wide-character curses library with its panel, menu and form libraries and headers, for compiling terminal programs; the commands clear, reset, tput, tic and infocmp; and the terminfo descriptions of the usual terminals.
category=Libraries
publisher=GNU Project
license=MIT
icon=terminal
tone=grey
EOF
  modes "$item"
  printf 'ncurses built: %s (%s terminfo entries)\n' "$item" "$(find "$files/share/terminfo" -type f | wc -l)"
}

build_readline() {
  local src="$WORK_DIR/readline-$READLINE_VERSION" obj="$WORK_DIR/build-readline" stage="$WORK_DIR/stage-readline"
  [ -f "$MLIBC_ROOT/lib/libncursesw.a" ] || { echo "ncurses is not in the sysroot: build it first" >&2; exit 2; }
  fetch "https://ftp.gnu.org/gnu/readline/readline-$READLINE_VERSION.tar.gz" "$WORK_DIR/readline-$READLINE_VERSION.tar.gz" "$READLINE_SHA256"
  rm -rf "$src" "$obj" "$stage"
  tar -C "$WORK_DIR" -xf "$WORK_DIR/readline-$READLINE_VERSION.tar.gz"
  mkdir -p "$obj"; cd "$obj"
  # What configure cannot find out without running a program (as tools/build-bash.sh).
  # tcgetwinsize is declared by mlibc but has no InstantOS sysdep: the ioctl instead.
  cat > config.cache <<'EOF'
bash_cv_termcap_lib=libncurses
bash_cv_have_mbstate_t=yes
bash_cv_func_sigsetjmp=present
bash_cv_func_strcoll_broken=no
bash_cv_signal_vintage=posix
bash_cv_must_reinstall_sighandlers=no
bash_cv_func_ctype_nonascii=yes
bash_cv_wcwidth_broken=no
ac_cv_func_setvbuf_reversed=no
ac_cv_func_strcoll_works=yes
ac_cv_func_tcgetwinsize=no
ac_cv_func_tcsetwinsize=no
EOF
  CC="$CC" CFLAGS="$TARGET_CFLAGS" LDFLAGS="$TARGET_LDFLAGS" LIBS="-lc" AR="$AR" RANLIB="$RANLIB" \
  "$src/configure" --host=x86_64-unknown-elf --build=x86_64-linux-gnu --prefix=/usr --cache-file=config.cache \
    --disable-shared --enable-static --with-curses --disable-install-examples --enable-multibyte
  make -j"$(nproc)" static
  make DESTDIR="$stage" install-static

  cp "$stage/usr/lib/libreadline.a" "$stage/usr/lib/libhistory.a" "$MLIBC_ROOT/lib/"
  rm -rf "$MLIBC_ROOT/include/readline"; cp -r "$stage/usr/include/readline" "$MLIBC_ROOT/include/"
  mkdir -p "$MLIBC_ROOT/lib/pkgconfig"
  for pc in readline history; do
    [ -f "$stage/usr/lib/pkgconfig/$pc.pc" ] && sed "s|^prefix=/usr|prefix=$MLIBC_ROOT|" "$stage/usr/lib/pkgconfig/$pc.pc" > "$MLIBC_ROOT/lib/pkgconfig/$pc.pc"
  done

  local item="$BUILD_DIR/readline/item" files
  files="$item/files"
  rm -rf "$BUILD_DIR/readline"
  mkdir -p "$files/lib/pkgconfig" "$files/include" "$files/share/doc/readline"
  cp "$stage/usr/lib/libreadline.a" "$stage/usr/lib/libhistory.a" "$files/lib/"
  cp -r "$stage/usr/include/readline" "$files/include/"
  cp "$stage"/usr/lib/pkgconfig/*.pc "$files/lib/pkgconfig/" 2>/dev/null || true
  cp "$src/COPYING" "$src/README" "$files/share/doc/readline/"
  cat > "$item/meta" <<EOF
kind=package
name=GNU Readline
version=$READLINE_VERSION
summary=Line editing and history for programs that read commands
description=GNU Readline $READLINE_VERSION and its history library, with the headers, for compiling programs whose prompt edits lines the way bash's does (link -lreadline -lncursesw).
category=Libraries
publisher=GNU Project
license=GPL 3
icon=terminal
tone=grey
depends=ncurses
EOF
  modes "$item"
  printf 'readline built: %s\n' "$item"
}

[ "$ONLY" = readline ] || build_ncurses
[ "$ONLY" = ncurses ] || build_readline
ls -l "$MLIBC_ROOT/lib/libncursesw.a" "$MLIBC_ROOT/lib/libreadline.a" 2>/dev/null || true
