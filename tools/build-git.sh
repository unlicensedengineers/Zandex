#!/usr/bin/env bash
# Cross-build Git for InstantOS against the mlibc sysroot, as a Store item
# (build/git/item: meta + files/, a "package" that unpacks into /usr or
# ~/.local). Git's own Makefile, driven through the Ladybird port's
# instantos-cc (clang for "Linux" with mlibc's headers, startup and libraries).
#
# What it has: every builtin, the shell-script commands (bash is /bin/sh),
# https:// and http:// remotes (git-remote-https: static libcurl with the
# system's OpenSSL), ssh:// only once an ssh client exists. Left out: Perl,
# Python and Tcl/Tk commands (send-email, svn, gitk, git gui), gettext
# (English only), iconv (commit encodings other than UTF-8), expat (pushing
# over dumb WebDAV http).
#
# RUNTIME_PREFIX: git finds its helpers (libexec/git-core), templates and its
# system configuration (etc/gitconfig, which points https at the system's CA
# bundle) relative to the program itself (/proc/self/exe), so the same files
# work under /usr (root's install) and ~/.local (a user's).
#
# Prerequisites: tools/build-mlibc.sh, tools/build-zlib.sh,
# tools/build-openssl.sh, tools/build-libcurl.sh
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
export MLIBC_ROOT="${MLIBC_ROOT:-$BUILD_DIR/mlibc-root}"
GIT_VERSION="${GIT_VERSION:-2.56.1}"
GIT_SHA256="${GIT_SHA256:-f0b0bf89264b9bd2e1c640363e7529643989da76281600473c50745cd34a607f}"
GIT_ITEM_REVISION="${GIT_ITEM_REVISION:-1}"
GIT_URL="${GIT_URL:-https://www.kernel.org/pub/software/scm/git/git-${GIT_VERSION}.tar.xz}"
WORK_DIR="${WORK_DIR:-$HOME/git-port}"
SRC_DIR="$WORK_DIR/git-$GIT_VERSION"
OUT_DIR="${OUT_DIR:-$BUILD_DIR/git}"
CC="$ROOT/tools/ladybird-port/instantos-cc"
JOBS="${JOBS:-$(nproc)}"
export PATH="/usr/lib/llvm-20/bin:$PATH"

for f in lib/crt1.o lib/libc.so lib/libz.a lib/libssl.so.3 lib/libcurl.a include/curl/curl.h; do
  [ -f "$MLIBC_ROOT/$f" ] || { printf '%s missing from the sysroot; see the prerequisites\n' "$f" >&2; exit 2; }
done

mkdir -p "$WORK_DIR"
if [ ! -f "$WORK_DIR/git-$GIT_VERSION.tar.xz" ]; then
  printf 'fetching %s\n' "$GIT_URL"
  curl -fsSL "$GIT_URL" -o "$WORK_DIR/git-$GIT_VERSION.tar.xz"
fi
echo "$GIT_SHA256  $WORK_DIR/git-$GIT_VERSION.tar.xz" | sha256sum -c --quiet - || {
  echo "git-$GIT_VERSION.tar.xz does not have the pinned checksum: not building it" >&2; exit 1; }
rm -rf "$SRC_DIR"
tar -C "$WORK_DIR" -xf "$WORK_DIR/git-$GIT_VERSION.tar.xz"
for p in "$ROOT"/tools/git-port/*.patch; do patch -d "$SRC_DIR" -p1 --quiet < "$p"; done

# Read after config.mak.uname, so these override what it sets for Linux.
cat > "$SRC_DIR/config.mak" <<EOF
uname_S = Linux
uname_M = x86_64
uname_O = GNU/Linux
uname_R = 6.0
CC = $CC
AR = llvm-ar
STRIP = llvm-strip
CFLAGS = -O2 -g0 -Wno-unused-command-line-argument
LDFLAGS =
prefix = /usr
RUNTIME_PREFIX = YesPlease
gitexecdir = libexec/git-core
template_dir = share/git-core/templates
sysconfdir = etc
ETC_GITCONFIG = etc/gitconfig
ETC_GITATTRIBUTES = etc/gitattributes
SHELL_PATH = /bin/sh
NO_PERL = YesPlease
NO_PYTHON = YesPlease
NO_TCLTK = YesPlease
NO_GETTEXT = YesPlease
NO_ICONV = YesPlease
NO_EXPAT = YesPlease
NO_OPENSSL = YesPlease
NO_REGEX = YesPlease
NO_SVN_TESTS = YesPlease
NO_INSTALL_HARDLINKS = YesPlease
INSTALL_SYMLINKS = YesPlease
SKIP_DASHED_BUILT_INS = YesPlease
HAVE_SYSINFO =
HAVE_SYNC_FILE_RANGE =
FSMONITOR_DAEMON_BACKEND =
FSMONITOR_OS_SETTINGS =
NO_RUST = YesPlease
CSPRNG_METHOD = getentropy
ZLIB_PATH = $MLIBC_ROOT
CURLDIR = $MLIBC_ROOT
CURL_LDFLAGS = -lcurl -lssl -lcrypto -lz
EOF

make -C "$SRC_DIR" -j"$JOBS" all > "$WORK_DIR/make.log" 2>&1 || {
  grep -B2 -A6 -E "error|Error" "$WORK_DIR/make.log" | head -60 >&2; echo "git build failed (log: $WORK_DIR/make.log)" >&2; exit 1; }

STAGE="$WORK_DIR/stage"
rm -rf "$STAGE"
make -C "$SRC_DIR" install DESTDIR="$STAGE" > "$WORK_DIR/install.log" 2>&1 || {
  tail -20 "$WORK_DIR/install.log" >&2; exit 1; }

# The Store item: the files under /usr, as a package.
ITEM="$OUT_DIR/item"
FILES="$ITEM/files"
rm -rf "$OUT_DIR"
mkdir -p "$FILES"
cp -a "$STAGE/usr/." "$FILES/"
find "$FILES" -type f -perm -u+x -exec sh -c 'file -b "$1" | grep -q ELF && llvm-strip "$1"' _ {} \;
# The commands this build leaves out are scripts that only say so: gone, so
# git answers "not a git command" for them as for any other.
for f in "$FILES"/bin/git-* "$FILES"/libexec/git-core/git-*; do
  [ -f "$f" ] && [ ! -L "$f" ] && grep -q "was built without support for" "$f" 2>/dev/null && rm -f "$f"
done
find "$FILES" -xtype l -delete
mkdir -p "$FILES/etc"
cat > "$FILES/etc/gitconfig" <<'EOF'
# The system configuration of Git on InstantOS (git config --system).
[http]
	sslCAInfo = /etc/ssl/certs/ca-certificates.crt
[init]
	defaultBranch = main
EOF
ITEM_VERSION="$GIT_VERSION"
[ "$GIT_ITEM_REVISION" = 1 ] || ITEM_VERSION="$GIT_VERSION-$GIT_ITEM_REVISION"
cat > "$ITEM/meta" <<EOF
kind=package
name=Git
version=$ITEM_VERSION
summary=Distributed version control
description=Git $GIT_VERSION for the terminal: every git command, clone and fetch over https:// and http://, local repositories and the shell-script commands. Not in it: git send-email, git svn, gitk and git gui, and translations.
category=Developer tools
publisher=The Git project
license=GPL-2.0
icon=terminal
tone=orange
EOF

printf 'Git built: %s\n' "$ITEM"
ls -l "$FILES/bin"
du -sh "$FILES"
