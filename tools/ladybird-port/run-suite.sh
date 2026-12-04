#!/bin/bash
# Boots InstantOS with a root disk that holds the port's libraries, programs and
# files, and runs programs there one after the other; passes if all exit 0.
#
#   run-suite.sh "/usr/bin/js /files/a.js" "/usr/bin/test-js-runtime ..."
#
#   PORT     the work directory (installed, build); ~/ladybird
#   BUILD    Ladybird's build there: build (default) or build-gui
#   FILES    directories to put on the disk: /host/dir:/disk/path ...
#   DISK_MB  the disk's size (1024); QEMU_* as tools/run-os-testsuite.sh
#   OUT_DIR  scratch and log
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../.." && pwd)"
: "${PORT:=$HOME/ladybird}" "${BUILD:=build}" "${DISK_MB:=1024}" "${OUT_DIR:=$PORT/suite}"
export MLIBC_ROOT="${MLIBC_ROOT:-$tree/build/mlibc-root}"
export PATH="/opt/tools/bin:/usr/lib/llvm-20/bin:$HOME/.cargo/bin:$PATH"
B="$PORT/$BUILD"; root="$OUT_DIR/root"
mkdir -p "$OUT_DIR"; rm -rf "$root"
mkdir -p "$root"/{usr/bin,usr/lib,usr/share,etc,tmp,bin,lib,dev,proc,sys}

# Libraries under their sonames, and the programs.
for f in "$PORT"/installed/x64-instantos/lib/*.so* "$B"/lib/*.so* "$MLIBC_ROOT"/lib/libc++.so.1 "$MLIBC_ROOT"/lib/libc++abi.so.1 "$MLIBC_ROOT"/lib/libunwind.so.1; do
  [ -e "$f" ] && [ ! -L "$f" -o "${f##*/}" != "${f##*/lib*.so}" ] || continue
  soname="$(llvm-readelf -d "$f" 2>/dev/null | sed -n 's/.*SONAME.*\[\(.*\)\].*/\1/p')"
  [ -n "$soname" ] && [ ! -e "$root/usr/lib/$soname" ] && llvm-strip -o "$root/usr/lib/$soname" "$f"
done
for f in "$B"/bin/*; do
  [ -f "$f" ] && llvm-readelf -h "$f" >/dev/null 2>&1 && llvm-strip -o "$root/usr/bin/${f##*/}" "$f"
done
mkdir -p "$root/usr/share/fonts"
cp "$tree"/assets/fonts/*.ttf "$root/usr/share/fonts/" 2>/dev/null || true
mkdir -p "$root/usr/share/fontconfig"
cp "$here/fonts.conf" "$root/usr/share/fontconfig/"
for pair in ${FILES:-}; do
  mkdir -p "$root${pair#*:}"
  cp -a "${pair%%:*}"/. "$root${pair#*:}/"
done
echo "InstantOS ext4 in-OS test seed" > "$root/readme.txt"   # what the kernel's ext4 self-test reads
rm -f "$OUT_DIR/root.img"
truncate -s "${DISK_MB}M" "$OUT_DIR/root.img"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d "$root" "$OUT_DIR/root.img"

list=; for p in "$@"; do list="$list\"$p\","; done
printf '#define PROGRAMS %s\n#include "%s"\n' "${list%,}" "$tree/tools/thread-suite/runner.c" > "$OUT_DIR/runner_main.c"
EXTRA=
# The CA bundle (tools/fetch-cacert.sh): /etc/ssl/certs/ca-certificates.crt.
[ -f "${CACERT:=$tree/build/cacert/cacert.pem}" ] && EXTRA="ssl/certs/ca-certificates.crt:$CACERT"
for lib in ld-instantos.so libc.so libm.so libdl.so libpthread.so librt.so; do EXTRA="$EXTRA lib/mlibc/$lib:$MLIBC_ROOT/lib/$lib"; done
# Tools (kprof) when built: EXTRA_TOOLS="kprof ..." from build/net-tools.
for t in ${EXTRA_TOOLS:-}; do EXTRA="$EXTRA bin/$t:$tree/build/net-tools/$t"; done
export SUITE_TAG=threads RUNNER_SRC="$OUT_DIR/runner_main.c" EXTRA_INITRD="$EXTRA" SUITE_DISK="$OUT_DIR/root.img" OUT_DIR
export QEMU_SMP="${QEMU_SMP:-4}" QEMU_MEM="${QEMU_MEM:-3G}" QEMU_TIMEOUT="${QEMU_TIMEOUT:-900}" QEMU_ACCEL="${QEMU_ACCEL:-kvm}" SKIP_CMAKE="${SKIP_CMAKE:-1}"
exec "$tree/tools/run-os-testsuite.sh"
