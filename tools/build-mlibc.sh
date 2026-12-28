#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MLIBC_SOURCE_DIR="${MLIBC_SOURCE_DIR:-$ROOT/outside/iUserApps/outside/mlibc}"
MLIBC_BUILD_DIR="${MLIBC_BUILD_DIR:-$ROOT/build/mlibc-build}"
MLIBC_INSTALL_DIR="${MLIBC_INSTALL_DIR:-$ROOT/build/mlibc-root}"
MESON="${MESON:-meson}"
SYSDEPS_SOURCE="$ROOT/outside/iUserApps/outside/mlibc-sysdeps/instantos"
SYSDEPS_DEST="$MLIBC_SOURCE_DIR/sysdeps/instantos"
CROSS_FILE="${MLIBC_CROSS_FILE:-$ROOT/tools/mlibc/instantos-x86_64.ini}"

if [ ! -f "$MLIBC_SOURCE_DIR/meson.build" ]; then
  printf 'mlibc source not found: %s\n' "$MLIBC_SOURCE_DIR" >&2
  printf 'run tools/fetch-mlibc.sh first or set MLIBC_SOURCE_DIR\n' >&2
  exit 2
fi

rm -rf "$SYSDEPS_DEST"
mkdir -p "$SYSDEPS_DEST"
cp -R "$SYSDEPS_SOURCE/." "$SYSDEPS_DEST/"
mkdir -p "$SYSDEPS_DEST/include/abi-bits"
for source in "$MLIBC_SOURCE_DIR"/abis/linux/*.h; do
  header="$(basename "$source")"
  ln -sf "../../../../abis/linux/$header" "$SYSDEPS_DEST/include/abi-bits/$header"
done

if ! grep -q "host_machine.system() == 'instantos'" "$MLIBC_SOURCE_DIR/meson.build"; then
  tmp="$(mktemp)"
  awk '
    /# ANCHOR: demo-sysdeps/ {
      print "elif host_machine.system() == '\''instantos'\''"
      print "\tsubdir('\''sysdeps/instantos'\'')"
    }
    { print }
  ' "$MLIBC_SOURCE_DIR/meson.build" > "$tmp"
  mv "$tmp" "$MLIBC_SOURCE_DIR/meson.build"
fi

# InstantOS fixes to mlibc itself. instantos-fixes.patch: stdio reclassifies a
# stream whose fd became a pipe, qsort_r without C++23 "deducing this" (GCC 13
# builds mlibc too), readdir errors return NULL. instantos-threads.patch: locks
# and condition variables make no syscall without contention and wake one waiter,
# semaphores, deferred cancellation, threads give back their stack and TCB.
# instantos-mm.patch: memfd_create without the Linux option.
# instantos-posix.patch: nl_types.h (message catalogues).
# instantos-net.patch: recvmmsg and sendmmsg; a resolver that tries every name
# server more than once, takes long answers (TCP) and knows an empty one; ppoll
# without a mask is poll (it made two sigprocmask syscalls a wait).
# instantos-string.patch: memcpy/memset with rep movsb/stosb from 256 bytes,
# memmove and strlen a word at a time (they went byte by byte).
# instantos-tls.patch: __tls_get_addr takes ld.so's TLS lock only to make a
# thread's block, not on every access.
# instantos-stdio-lock.patch: a lock on the list of open FILEs (threads opening
# and closing files at once broke it: getaddrinfo reads /etc/hosts).
# instantos-keys.patch: a thread key's value is null before its destructor runs
# (POSIX; abseil in Node.js asserts it and aborted at exit).
# instantos-uio.patch: preadv and pwritev (they were stubs that abort).
# instantos-unicode.patch: the built-in locale's character classes and case maps
# for all of Unicode, and wcwidth's tables (made by tools/unicode/gen-tables.py).
# instantos-strftime.patch: strftime knows %u %V %G %g %s %C %P and widths like
# %4Y, and copies a conversion it does not know through (it aborted the program).
# instantos-mutex-destroy.patch: destroying a locked mutex returns EBUSY (it aborted;
# SDL2 does it at exit).
# instantos-dlopen.patch: dlopen of a library whose dependencies cannot all be
# found fails (NULL, dlerror) instead of ending the program (Java probing glibc
# natives: JNA's, Netty's).
# instantos-pathconf.patch: pathconf/fpathconf answer every _PC_ name as Linux does
# (libc++ std::filesystem::current_path threw on _PC_PATH_MAX: OpenAL Soft).
# instantos-cpuclock.patch: pthread_getcpuclockid/clock_getcpuclockid give
# Linux-encoded CPU-time clocks (Java asked thousands of times, each printing
# "always returns ENOENT").
# instantos-spawn.patch: posix_spawn without fork, through the kernel's
# process_spawn in its posix-child mode (the sysdeps' __instantos_spawn); the
# fork path stays for what it cannot do the same way (plans/native-abi.md step 7).
# instantos-origin.patch: ld.so takes DF_ORIGIN/DF_1_ORIGIN without a warning
# (it expands $ORIGIN in every object's paths; Rust's programs all have them).
# instantos-alloc.patch: malloc returns NULL when the kernel has no memory for a
# large block (it aborted; std's try_reserve tests ask for absurd sizes).
# instantos-strtod.patch: strtod/strtof/strtold (and the wide ones) are musl's
# floatscan, correctly rounded with ERANGE (mlibc's own was off by an ulp or more).
# instantos-public-malloc.patch: memory the caller frees (getline/getdelim, scanf's
# %ms, realpath(p, NULL), open_memstream) comes from the public malloc, which a
# program may replace (Chromium's PartitionAlloc aborted on mlibc's own blocks),
# and getserv*/getproto* give their frg::string memory back to mlibc's allocator.
# instantos-home-lib.patch: ld.so searches $HOME/.local/lib after the system's
# directories, where the Store installs an account's own libraries (apps
# installed for one account could not find their libc++, SDL2 or Qt).
# instantos-time.patch: time zones of its own (mlibc/tz.hpp: TZif files with
# 64-bit times and footers, POSIX rules; tools/run-tz-fixtures.sh); mktime uses
# the zone and normalizes its tm, and tm_yday was a day late after February,
# which made gnulib's mktime (date -s) a day off.
# instantos-pow.patch: pow is musl 1.2.5's (0.54 ULP); the old one missed the
# last digit in nearly 10 % of random calls, which web pages see (JavaScript's Math.pow).
for FIXES in "$ROOT/tools/mlibc/instantos-fixes.patch" "$ROOT/tools/mlibc/instantos-threads.patch" \
             "$ROOT/tools/mlibc/instantos-mm.patch" "$ROOT/tools/mlibc/instantos-posix.patch" \
             "$ROOT/tools/mlibc/instantos-net.patch" "$ROOT/tools/mlibc/instantos-string.patch" \
             "$ROOT/tools/mlibc/instantos-tls.patch" "$ROOT/tools/mlibc/instantos-stdio-lock.patch" \
             "$ROOT/tools/mlibc/instantos-keys.patch" "$ROOT/tools/mlibc/instantos-uio.patch" \
             "$ROOT/tools/mlibc/instantos-unicode.patch" "$ROOT/tools/mlibc/instantos-strftime.patch" \
             "$ROOT/tools/mlibc/instantos-mutex-destroy.patch" "$ROOT/tools/mlibc/instantos-dlopen.patch" \
             "$ROOT/tools/mlibc/instantos-pathconf.patch" "$ROOT/tools/mlibc/instantos-cpuclock.patch" \
             "$ROOT/tools/mlibc/instantos-spawn.patch" "$ROOT/tools/mlibc/instantos-origin.patch" \
             "$ROOT/tools/mlibc/instantos-alloc.patch" "$ROOT/tools/mlibc/instantos-strtod.patch" \
             "$ROOT/tools/mlibc/instantos-public-malloc.patch" "$ROOT/tools/mlibc/instantos-home-lib.patch" \
             "$ROOT/tools/mlibc/instantos-time.patch" "$ROOT/tools/mlibc/instantos-pow.patch"; do
  if git -C "$MLIBC_SOURCE_DIR" apply --check "$FIXES" 2>/dev/null; then
    git -C "$MLIBC_SOURCE_DIR" apply "$FIXES"
  elif ! git -C "$MLIBC_SOURCE_DIR" apply --check --reverse "$FIXES" 2>/dev/null; then
    printf 'mlibc fixes neither apply nor are applied: %s
' "$FIXES" >&2
    exit 2
  fi
done

# tools/build-zandex-libc.sh builds the same source for native programs.
if [ "${MLIBC_PATCH_ONLY:-0}" = "1" ]; then
  exit 0
fi

if [ "${MLIBC_CLEAN:-0}" = "1" ]; then
  rm -rf "$MLIBC_BUILD_DIR"
fi

# Libraries are searched in /lib/mlibc (the initrd's), then /usr/lib: a toolchain
# on the root disk keeps its runtime there (gcc's libstdc++.so.6, libgcc_s.so.1),
# as on Linux, so C++ programs built in-OS find it.
if [ -d "$MLIBC_BUILD_DIR" ] && [ -f "$MLIBC_BUILD_DIR/meson-private/coredata.dat" ]; then
  "$MESON" setup --reconfigure "$MLIBC_BUILD_DIR" "$MLIBC_SOURCE_DIR" \
    --cross-file "$CROSS_FILE" \
    --prefix "$MLIBC_INSTALL_DIR" \
    -Dbuild_tests=false \
    -Dposix_option=enabled \
    -Dlinux_option=disabled \
    -Dglibc_option=enabled \
    -Dbsd_option=enabled \
    -Dlibgcc_dependency=false \
    "-Ddefault_library_paths=['/lib/mlibc','/usr/lib']" \
    -Dld_library_name=ld-instantos
else
  "$MESON" setup "$MLIBC_BUILD_DIR" "$MLIBC_SOURCE_DIR" \
    --cross-file "$CROSS_FILE" \
    --prefix "$MLIBC_INSTALL_DIR" \
    -Dbuild_tests=false \
    -Dposix_option=enabled \
    -Dlinux_option=disabled \
    -Dglibc_option=enabled \
    -Dbsd_option=enabled \
    -Dlibgcc_dependency=false \
    "-Ddefault_library_paths=['/lib/mlibc','/usr/lib']" \
    -Dld_library_name=ld-instantos
fi

# frigg (a subproject meson fetched during setup above) uses C++23 "deducing
# this" in span.hpp, which GCC 13 cannot compile (tools/mlibc/frigg-gcc13.patch).
FRIGG_DIR="$MLIBC_SOURCE_DIR/subprojects/frigg"
FRIGG_FIX="$ROOT/tools/mlibc/frigg-gcc13.patch"
if [ -d "$FRIGG_DIR/.git" ] && git -C "$FRIGG_DIR" apply --check "$FRIGG_FIX" 2>/dev/null; then
  git -C "$FRIGG_DIR" apply "$FRIGG_FIX"
fi

"$MESON" compile -C "$MLIBC_BUILD_DIR"
"$MESON" install -C "$MLIBC_BUILD_DIR" --destdir / --only-changed   # what depends on a header is not built again for nothing
# Install supplementary headers that live in the instantos sysdeps include dir
# but are not part of mlibc's own install_headers set (e.g. mntent.h, whose
# getmntent() family is provided by the sysdeps builtins).
if [ -f "$SYSDEPS_SOURCE/include/mntent.h" ]; then
  cmp -s "$SYSDEPS_SOURCE/include/mntent.h" "$MLIBC_INSTALL_DIR/include/mntent.h" ||
    cp "$SYSDEPS_SOURCE/include/mntent.h" "$MLIBC_INSTALL_DIR/include/mntent.h"
fi
# The audio client (audio-manager's protocol, raw syscalls) lives in ilibcxx, for
# native programs and mlibc ones alike: Ladybird's AudioServer includes it.
AUDIO_H="$ROOT/outside/iUserApps/outside/ilibcxx/include/instantos/audio.h"
cmp -s "$AUDIO_H" "$MLIBC_INSTALL_DIR/include/instantos/audio.h" ||
  install -D -m 644 "$AUDIO_H" "$MLIBC_INSTALL_DIR/include/instantos/audio.h"
# The system clipboard (Ladybird's front end, the compositor).
CLIPBOARD_H="$ROOT/outside/iUserApps/outside/ilibcxx/include/instantos/clipboard.h"
cmp -s "$CLIPBOARD_H" "$MLIBC_INSTALL_DIR/include/instantos/clipboard.h" ||
  install -D -m 644 "$CLIPBOARD_H" "$MLIBC_INSTALL_DIR/include/instantos/clipboard.h"
# Screen capture (the compositor's capture sessions: capture-test, Chromium's
# desktop capturer, the screen recorder).
SETTINGS_H="$ROOT/outside/iUserApps/outside/ilibcxx/include/instantos/settings.h"
cmp -s "$SETTINGS_H" "$MLIBC_INSTALL_DIR/include/instantos/settings.h" ||
  install -D -m 644 "$SETTINGS_H" "$MLIBC_INSTALL_DIR/include/instantos/settings.h"
CAPTURE_H="$ROOT/outside/iUserApps/outside/ilibcxx/include/instantos/capture.h"
cmp -s "$CAPTURE_H" "$MLIBC_INSTALL_DIR/include/instantos/capture.h" ||
  install -D -m 644 "$CAPTURE_H" "$MLIBC_INSTALL_DIR/include/instantos/capture.h"
# Strip the installed runtime libraries: the debug build of libc.so is ~9 MiB
# but strips to ~1 MiB, which matters for fitting the initrd in the EFI image.
for lib in libc.so ld-instantos.so libdl.so libm.so libpthread.so librt.so; do
  if [ -f "$MLIBC_INSTALL_DIR/lib/$lib" ]; then
    "${LLVM_STRIP:-llvm-strip}" --strip-all "$MLIBC_INSTALL_DIR/lib/$lib" 2>/dev/null || true
  fi
done
printf 'mlibc installed to: %s\n' "$MLIBC_INSTALL_DIR"
