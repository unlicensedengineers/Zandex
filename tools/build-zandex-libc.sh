#!/usr/bin/env bash
# The native C library (plans/native-toolchain.md step 1): mlibc's portable code
# with the InstantOS sysdeps built as system "zandex" (ZANDEX_NATIVE: native.hpp
# routes every call the kernel refuses native programs). It installs into
# build/zandex-root (the sysroot of x86_64-unknown-zandex); the image carries its
# libraries in /System/Libraries, where its loader ld-zandex.so searches.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MLIBC_SOURCE_DIR="${MLIBC_SOURCE_DIR:-$ROOT/outside/iUserApps/outside/mlibc}"
BUILD_DIR="${ZANDEX_LIBC_BUILD_DIR:-$ROOT/build/zandex-libc-build}"
INSTALL_DIR="${ZANDEX_ROOT:-$ROOT/build/zandex-root}"
MESON="${MESON:-meson}"
SYSDEPS_SOURCE="$ROOT/outside/iUserApps/outside/mlibc-sysdeps/instantos"
SYSDEPS_DEST="$MLIBC_SOURCE_DIR/sysdeps/zandex"

# The shared source's own fixes (applied once, by the posix build's script).
MLIBC_PATCH_ONLY=1 bash "$ROOT/tools/build-mlibc.sh"

rm -rf "$SYSDEPS_DEST"
mkdir -p "$SYSDEPS_DEST"
cp -R "$SYSDEPS_SOURCE/." "$SYSDEPS_DEST/"
mkdir -p "$SYSDEPS_DEST/include/abi-bits"
for source in "$MLIBC_SOURCE_DIR"/abis/linux/*.h; do
  ln -sf "../../../../abis/linux/$(basename "$source")" "$SYSDEPS_DEST/include/abi-bits/$(basename "$source")"
done
if ! grep -q "host_machine.system() == 'zandex'" "$MLIBC_SOURCE_DIR/meson.build"; then
  tmp="$(mktemp)"
  awk '
    /# ANCHOR: demo-sysdeps/ {
      print "elif host_machine.system() == '\''zandex'\''"
      print "\tsubdir('\''sysdeps/zandex'\'')"
    }
    { print }
  ' "$MLIBC_SOURCE_DIR/meson.build" > "$tmp"
  mv "$tmp" "$MLIBC_SOURCE_DIR/meson.build"
fi

opts=(--cross-file "$ROOT/tools/mlibc/zandex-x86_64.ini" --prefix "$INSTALL_DIR"
      -Dbuild_tests=false -Dposix_option=enabled -Dlinux_option=disabled
      -Dglibc_option=enabled -Dbsd_option=enabled -Dlibgcc_dependency=false
      "-Ddefault_library_paths=['/System/Libraries']" -Dld_library_name=ld-zandex)
if [ "${ZANDEX_LIBC_CLEAN:-0}" = "1" ]; then rm -rf "$BUILD_DIR"; fi
if [ -f "$BUILD_DIR/meson-private/coredata.dat" ]; then
  "$MESON" setup --reconfigure "$BUILD_DIR" "$MLIBC_SOURCE_DIR" "${opts[@]}"
else
  "$MESON" setup "$BUILD_DIR" "$MLIBC_SOURCE_DIR" "${opts[@]}"
fi
"$MESON" compile -C "$BUILD_DIR"
"$MESON" install -C "$BUILD_DIR" --destdir / --only-changed
for h in mntent.h; do
  [ -f "$SYSDEPS_SOURCE/include/$h" ] && install -m 644 "$SYSDEPS_SOURCE/include/$h" "$INSTALL_DIR/include/$h"
done
# As glibc and musl: <sys/ioctl.h> gives struct winsize and the terminal ioctls
# (mlibc keeps them in <termios.h> without its Linux option; LLVM 22 needs them).
python3 - "$INSTALL_DIR/include/sys/ioctl.h" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
if "zandex: terminal ioctls" not in s:
    s = s.replace("""#   include <sys/ttydefaults.h>
#endif
""", """#   include <sys/ttydefaults.h>
#else
/* zandex: terminal ioctls, as <sys/ioctl.h> gives them on Linux */
#	include <bits/winsize.h>
#	ifndef TIOCGWINSZ
#		define TIOCSCTTY 0x540E
#		define TIOCGPGRP 0x540F
#		define TIOCSPGRP 0x5410
#		define TIOCGWINSZ 0x5413
#		define TIOCSWINSZ 0x5414
#		define TIOCGSID 0x5429
#	endif
#endif
""", 1)
    assert "zandex: terminal ioctls" in s, p
    open(p, "w").write(s)
PY
for lib in libc.so ld-zandex.so libdl.so libm.so libpthread.so librt.so; do
  [ -f "$INSTALL_DIR/lib/$lib" ] && "${LLVM_STRIP:-llvm-strip}" --strip-all "$INSTALL_DIR/lib/$lib" 2>/dev/null || true
done
printf 'native C library installed to: %s\n' "$INSTALL_DIR"
