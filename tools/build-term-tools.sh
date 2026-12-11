#!/usr/bin/env bash
# Cross-build the terminal essentials for Zandex as Store items (plans/ports.md
# step 1): nano, less, vim, tmux (with libevent), jq and sqlite (the sqlite3
# shell; libsqlite3.a and sqlite3.h also go into the sysroot for later ports).
#
# Each is a "package" item in build/<name>/item (meta + files/, unpacked into
# /usr or ~/.local), built with tools/ladybird-port/instantos-cc (clang for
# "Linux" with mlibc's headers and libraries): configure scripts see Linux, and
# programs are mlibc PIEs. ncurses (and readline) are linked statically from the
# sysroot, so each item needs nothing but the system.
#
#   ONLY="nano vim"   build these only (default: all, in the order below)
#   WORK_DIR          sources and build trees (default ~/term-port)
#
# Prerequisites: tools/build-mlibc.sh, tools/build-ncurses.sh.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
export MLIBC_ROOT="${MLIBC_ROOT:-$BUILD_DIR/mlibc-root}"
WORK_DIR="${WORK_DIR:-$HOME/term-port}"
CC="$ROOT/tools/ladybird-port/instantos-cc"
JOBS="${JOBS:-$(nproc)}"
ONLY="${ONLY:-nano less vim libevent tmux jq sqlite}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
export AR=llvm-ar RANLIB=llvm-ranlib STRIP=llvm-strip

for f in lib/crt1.o lib/libc.so lib/libncursesw.a lib/libreadline.a include/curses.h; do
  [ -f "$MLIBC_ROOT/$f" ] || { printf '%s missing from the sysroot; run tools/build-ncurses.sh\n' "$f" >&2; exit 2; }
done

NANO_VERSION=9.3        NANO_SHA256=a9affc52c9596ee0682bcdd4ceb3c0b235eb221d83d733dfd9b0dff45897cb0d
LESS_VERSION=710        LESS_SHA256=d1008fb78dcae1323ddab664bcb352a61f022b1b131bd8018548e021d975ec7a
VIM_VERSION=9.2.1507    VIM_SHA256=b1338428c40bc50d1d3da968570834f0cc08e0b35142b89ec5c494346f001d22
LIBEVENT_VERSION=2.1.13 LIBEVENT_SHA256=f7e9383b8c0baa81b687e5b5eecc01beefaf1b19b64151d95ed61647fe7a315c
TMUX_VERSION=3.8a       TMUX_SHA256=fabf29af2d69e2760f3d07aed912f281907290a25ec4459e31e4b8cff154d0c9
JQ_VERSION=1.8.2        JQ_SHA256=71b8d6e8f5fe81f6c6d0d110e3892251f6ce76ed095abd315e26e6e1193af3af
SQLITE_VERSION=3.55.0   SQLITE_TARBALL=sqlite-autoconf-3550000 SQLITE_YEAR=2026
SQLITE_SHA256=1d9c4569215c99f8e8e1c4a8aa405a89105de45bb1ce010a6bfba9dfa74049e8

mkdir -p "$WORK_DIR"
fetch() { # URL FILE SHA256: download once, then always check the pin
  [ -s "$WORK_DIR/$2" ] || { printf 'fetching %s\n' "$1"; curl -fsSL "$1" -o "$WORK_DIR/$2"; }
  echo "$3  $WORK_DIR/$2" | sha256sum -c --quiet - || { echo "$2 does not have the pinned checksum: not building it" >&2; exit 1; }
}
unpack() { # FILE DIR -> a fresh source tree at $WORK_DIR/DIR
  rm -rf "$WORK_DIR/$2"; tar -C "$WORK_DIR" -xf "$WORK_DIR/$1"
}
CONF=(--host=x86_64-unknown-linux-musl --build=x86_64-linux-gnu --prefix=/usr --sysconfdir=/etc
      --disable-nls)
CFLAGS_T="-O2 -g0"
# ncursesw is installed flat (include/curses.h), linked statically.
NC_CFLAGS=""
NC_LIBS="-l:libncursesw.a"

item() { # NAME VERSION: an empty item; prints its files dir
  local d="$BUILD_DIR/$1/item"
  rm -rf "$BUILD_DIR/$1"; mkdir -p "$d/files"; echo "$d/files"
}
meta() { # NAME then the meta lines on stdin
  cat > "$BUILD_DIR/$1/item/meta"
  local f="$BUILD_DIR/$1/item/files"
  find "$f" -type d -exec chmod 755 {} +; find "$f" -type f -exec chmod 644 {} +
  [ ! -d "$f/bin" ] || chmod 755 "$f/bin"/*
  [ ! -d "$f/libexec" ] || find "$f/libexec" -type f -exec chmod 755 {} +
  find "$f" -type f -perm -u+x -exec "$STRIP" --strip-unneeded {} + 2>/dev/null || true
  printf '%s: %s, %s\n' "$1" "$(du -sh "$f" | cut -f1)" "$BUILD_DIR/$1/item"
}

build_nano() {
  fetch "https://www.nano-editor.org/dist/latest/nano-$NANO_VERSION.tar.xz" "nano-$NANO_VERSION.tar.xz" "$NANO_SHA256"
  unpack "nano-$NANO_VERSION.tar.xz" "nano-$NANO_VERSION"
  local src="$WORK_DIR/nano-$NANO_VERSION" files
  cd "$src"
  # The Linux virtual console (sys/vt.h, TIOCLINUX) is not there: nano reads
  # modifiers and the console's own keys through it only when on a VT.
  sed -i 's/^#ifdef __linux__$/#if defined(__linux__) \&\& !defined(__INSTANTOS__)/' src/nano.c src/winio.c src/global.c
  CC="$CC" CFLAGS="$CFLAGS_T $NC_CFLAGS" LIBS="$NC_LIBS" NCURSESW_CFLAGS="$NC_CFLAGS" NCURSESW_LIBS="$NC_LIBS" \
    ./configure "${CONF[@]}" --sysconfdir=/usr/etc --enable-utf8 --disable-libmagic --disable-speller
  make -j"$JOBS"
  files="$(item nano)"
  make DESTDIR="$files.stage" install
  mv "$files.stage/usr/"* "$files/"; rm -rf "$files.stage"
  rm -rf "$files/share/info" "$files/share/doc/nano/"*.html
  # syntax colouring on by default, as distributions ship it; /usr/etc, since an
  # item installs into /usr (the system's /etc is a RAM file system)
  mkdir -p "$files/etc"
  printf '## Zandex: colour every file type nano knows\ninclude "/usr/share/nano/*.nanorc"\nset constantshow\n' > "$files/etc/nanorc"
  meta nano <<EOF
kind=package
name=GNU nano
version=$NANO_VERSION
summary=A small, friendly text editor for the terminal
description=GNU nano $NANO_VERSION edits text files in the terminal, with the keys it lists at the bottom of the screen: syntax colouring for most languages, search and replace, undo, several files at once and mouse support.
category=Developer tools
publisher=GNU Project
license=GPL 3
icon=notepad
tone=green
EOF
}

build_less() {
  fetch "https://www.greenwoodsoftware.com/less/less-$LESS_VERSION.tar.gz" "less-$LESS_VERSION.tar.gz" "$LESS_SHA256"
  unpack "less-$LESS_VERSION.tar.gz" "less-$LESS_VERSION"
  local src="$WORK_DIR/less-$LESS_VERSION" files
  cd "$src"
  CC="$CC" CFLAGS="$CFLAGS_T $NC_CFLAGS" LIBS="$NC_LIBS" ./configure "${CONF[@]}" --with-regex=posix
  make -j"$JOBS"
  files="$(item less)"
  make DESTDIR="$files.stage" install
  mv "$files.stage/usr/"* "$files/"; rm -rf "$files.stage"
  meta less <<EOF
kind=package
name=less
version=$LESS_VERSION
summary=Page through long text a screen at a time
description=less $LESS_VERSION shows a file or a command's output one screen at a time, forwards and backwards, with search, marks and several files. man and git use it for their pages; lessecho and lesskey come with it.
category=Developer tools
publisher=Mark Nudelman
license=GPL 3 or the Less License
icon=file-text
tone=grey
EOF
}

build_vim() {
  fetch "https://github.com/vim/vim/archive/refs/tags/v$VIM_VERSION.tar.gz" "vim-$VIM_VERSION.tar.gz" "$VIM_SHA256"
  unpack "vim-$VIM_VERSION.tar.gz" "vim-$VIM_VERSION"
  local src="$WORK_DIR/vim-$VIM_VERSION" files
  cd "$src/src"
  # What configure cannot run a program to find out.
  export vim_cv_toupper_broken=no vim_cv_terminfo=yes vim_cv_tgetent=zero vim_cv_getcwd_broken=no \
    vim_cv_stat_ignores_slash=no vim_cv_memmove_handles_overlap=yes vim_cv_bcopy_handles_overlap=yes \
    vim_cv_memcpy_handles_overlap=yes vim_cv_tty_group=world vim_cv_tty_mode=0620 \
    ac_cv_sizeof_int=4 ac_cv_small_wchar_t=no
  # mlibc declares timer_create but Zandex has no POSIX timers (ENOSYS): vim then
  # uses setitimer for its timeouts.
  export vim_cv_timer_create=no vim_cv_timer_create_with_lrt=no
  CC="$CC" CFLAGS="$CFLAGS_T $NC_CFLAGS" LIBS="$NC_LIBS" ./configure "${CONF[@]}" \
    --with-features=huge --with-tlib=ncursesw --enable-multibyte --disable-gui --without-x \
    --disable-gpm --disable-sysmouse --disable-canberra --disable-libsodium --disable-selinux \
    --disable-xsmp --disable-netbeans --disable-channel --enable-terminal=no --disable-icon-cache-update \
    --disable-desktop-database-update
  make -j"$JOBS"
  files="$(item vim)"
  make DESTDIR="$files.stage" install
  mv "$files.stage/usr/"* "$files/"; rm -rf "$files.stage"
  rm -rf "$files/share/applications" "$files/share/icons" "$files/share/man/"[a-z][a-z]* "$files/share/man/"*.*
  # vi and view as on any Linux
  ln -sf vim "$files/bin/vi"
  meta vim <<EOF
kind=package
name=Vim
version=$VIM_VERSION
summary=The programmer's text editor
description=Vim $VIM_VERSION in the terminal (huge features): modes, text objects, macros, splits and tabs, syntax colouring and indenting for hundreds of languages, plugins in Vim script, :help with the whole manual, and vi, view, vimdiff and xxd.
category=Developer tools
publisher=The Vim project
license=Vim License
icon=code
tone=green
EOF
}

build_libevent() { # into the sysroot only, for tmux
  fetch "https://github.com/libevent/libevent/releases/download/release-$LIBEVENT_VERSION-stable/libevent-$LIBEVENT_VERSION-stable.tar.gz" \
    "libevent-$LIBEVENT_VERSION-stable.tar.gz" "$LIBEVENT_SHA256"
  unpack "libevent-$LIBEVENT_VERSION-stable.tar.gz" "libevent-$LIBEVENT_VERSION-stable"
  cd "$WORK_DIR/libevent-$LIBEVENT_VERSION-stable"
  CC="$CC" CFLAGS="$CFLAGS_T" ./configure "${CONF[@]}" --disable-shared --enable-static \
    --disable-openssl --disable-samples --disable-libevent-regress --disable-debug-mode
  make -j"$JOBS"
  make DESTDIR="$WORK_DIR/stage-libevent" install
  cp "$WORK_DIR/stage-libevent/usr/lib/"libevent*.a "$MLIBC_ROOT/lib/"
  cp -r "$WORK_DIR/stage-libevent/usr/include/"* "$MLIBC_ROOT/include/"
  echo "libevent: in the sysroot"
}

build_tmux() {
  [ -f "$MLIBC_ROOT/lib/libevent_core.a" ] || build_libevent
  fetch "https://github.com/tmux/tmux/releases/download/$TMUX_VERSION/tmux-$TMUX_VERSION.tar.gz" "tmux-$TMUX_VERSION.tar.gz" "$TMUX_SHA256"
  unpack "tmux-$TMUX_VERSION.tar.gz" "tmux-$TMUX_VERSION"
  local src="$WORK_DIR/tmux-$TMUX_VERSION" files
  cd "$src"
  CC="$CC" CFLAGS="$CFLAGS_T $NC_CFLAGS" \
    LIBEVENT_CORE_CFLAGS=" " LIBEVENT_CORE_LIBS="-l:libevent_core.a" LIBEVENT_CFLAGS=" " LIBEVENT_LIBS="-l:libevent_core.a" \
    LIBTINFO_CFLAGS="$NC_CFLAGS" LIBTINFO_LIBS="$NC_LIBS" LIBNCURSES_CFLAGS="$NC_CFLAGS" LIBNCURSES_LIBS="$NC_LIBS" \
    ./configure "${CONF[@]}" --disable-utempter --disable-systemd --disable-utf8proc
  make -j"$JOBS"
  files="$(item tmux)"
  make DESTDIR="$files.stage" install
  mv "$files.stage/usr/"* "$files/"; rm -rf "$files.stage"
  meta tmux <<EOF
kind=package
name=tmux
version=$TMUX_VERSION
summary=Several terminals in one, kept while you are away
description=tmux $TMUX_VERSION splits one terminal into windows and panes, each running its own program, and keeps them running when you detach: attach again later and everything is where you left it. Prefix key Ctrl+B.
category=Developer tools
publisher=Nicholas Marriott
license=ISC
icon=columns
tone=green
EOF
}

build_jq() {
  fetch "https://github.com/jqlang/jq/releases/download/jq-$JQ_VERSION/jq-$JQ_VERSION.tar.gz" "jq-$JQ_VERSION.tar.gz" "$JQ_SHA256"
  unpack "jq-$JQ_VERSION.tar.gz" "jq-$JQ_VERSION"
  local src="$WORK_DIR/jq-$JQ_VERSION" files
  cd "$src"
  # functions mlibc's libm has but its math.h does not declare: jq goes without
  local bessel=() f
  for f in j0 j1 jn y0 y1 yn drem scalb significand lgamma_r gamma_r exp10 pow10; do bessel+=("ac_cv_lib_m_$f=no"); done
  env "${bessel[@]}" CC="$CC" CFLAGS="$CFLAGS_T" ./configure "${CONF[@]}" --disable-shared --enable-static --enable-all-static=no \
    --with-oniguruma=builtin --disable-docs --disable-valgrind --disable-maintainer-mode
  make -j"$JOBS"
  files="$(item jq)"
  make DESTDIR="$files.stage" install
  mkdir -p "$files/bin" "$files/share/man/man1" "$files/share/doc/jq"
  cp "$files.stage/usr/bin/jq" "$files/bin/"
  cp "$files.stage/usr/share/man/man1/jq.1" "$files/share/man/man1/" 2>/dev/null || true
  cp "$src/COPYING" "$src/README.md" "$files/share/doc/jq/"
  rm -rf "$files.stage"
  meta jq <<EOF
kind=package
name=jq
version=$JQ_VERSION
summary=Slice, filter and reshape JSON in the terminal
description=jq $JQ_VERSION reads JSON and prints what a small program asks for: fields, filters, maps, sorting, grouping, arithmetic and string functions with regular expressions (Oniguruma). Like sed and awk, for JSON.
category=Developer tools
publisher=The jq project
license=MIT
icon=code
tone=amber
EOF
}

build_sqlite() {
  fetch "https://sqlite.org/$SQLITE_YEAR/$SQLITE_TARBALL.tar.gz" "$SQLITE_TARBALL.tar.gz" "$SQLITE_SHA256"
  unpack "$SQLITE_TARBALL.tar.gz" "$SQLITE_TARBALL"
  local src="$WORK_DIR/$SQLITE_TARBALL" files
  cd "$src"
  local defs="-DSQLITE_ENABLE_FTS5 -DSQLITE_ENABLE_RTREE -DSQLITE_ENABLE_MATH_FUNCTIONS -DSQLITE_ENABLE_COLUMN_METADATA -DSQLITE_ENABLE_DBSTAT_VTAB"
  # One compile: the shell and the library from the amalgamation.
  "$CC" $CFLAGS_T $defs -DHAVE_READLINE=1 $NC_CFLAGS -c sqlite3.c -o sqlite3.o
  "$CC" $CFLAGS_T $defs -DHAVE_READLINE=1 -c shell.c -o shell.o
  "$CC" shell.o sqlite3.o -l:libreadline.a $NC_LIBS -lm -ldl -lpthread -o sqlite3
  "$AR" rcs libsqlite3.a sqlite3.o
  cp libsqlite3.a "$MLIBC_ROOT/lib/"; cp sqlite3.h sqlite3ext.h "$MLIBC_ROOT/include/"
  files="$(item sqlite)"
  mkdir -p "$files/bin" "$files/lib/pkgconfig" "$files/include" "$files/share/man/man1"
  cp sqlite3 "$files/bin/"; cp libsqlite3.a "$files/lib/"; cp sqlite3.h sqlite3ext.h "$files/include/"
  cp sqlite3.1 "$files/share/man/man1/" 2>/dev/null || true
  cat > "$files/lib/pkgconfig/sqlite3.pc" <<EOF
prefix=/usr
libdir=\${prefix}/lib
includedir=\${prefix}/include

Name: SQLite
Description: SQL database engine
Version: $SQLITE_VERSION
Libs: -L\${libdir} -lsqlite3
Libs.private: -lm -ldl -lpthread
Cflags: -I\${includedir}
EOF
  meta sqlite <<EOF
kind=package
name=SQLite
version=$SQLITE_VERSION
summary=A whole SQL database in one file, and its shell
description=SQLite $SQLITE_VERSION: the sqlite3 shell for creating, querying and changing database files (line editing and history, .import and .dump, full-text search, R-trees, JSON and math functions), and libsqlite3.a with its headers for C programs.
category=Developer tools
publisher=SQLite (D. Richard Hipp)
license=Public domain
icon=grid
tone=blue
EOF
}

for name in $ONLY; do
  printf '=== %s\n' "$name"
  "build_$name"
done
