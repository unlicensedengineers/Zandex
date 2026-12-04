#!/bin/bash
# Boots InstantOS (KVM on hippo by default) with a root disk that holds d8, the
# C++ library and JavaScript files, and runs commands there one after the
# other; passes if all exit 0.
#
#   run-suite.sh "/usr/bin/d8 /js/hello.js" ...
#
#   PORT     the work directory; ~/v8-port        OUT   V8's build in $PORT/v8; out/instantos
#   FILES    directories to put on the disk: /host/dir:/disk/path ...  (tools/v8-port/js is /js)
#   DISK_MB  the disk's size (512); QEMU_* as tools/run-os-testsuite.sh; OUT_DIR scratch and log
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../.." && pwd)"
: "${PORT:=$HOME/v8-port}" "${OUT:=out/instantos}" "${DISK_MB:=512}" "${OUT_DIR:=$PORT/suite}"
export MLIBC_ROOT="${MLIBC_ROOT:-$tree/build/mlibc-root}"
export PATH="/opt/tools/bin:/usr/lib/llvm-20/bin:$PATH"
B="$PORT/v8/$OUT"; root="$OUT_DIR/root"
mkdir -p "$OUT_DIR"; rm -rf "$root"
mkdir -p "$root"/{usr/bin,usr/lib,etc,tmp,bin,lib,dev,proc,sys,js}
for f in "$MLIBC_ROOT"/lib/libc++.so.1 "$MLIBC_ROOT"/lib/libc++abi.so.1 "$MLIBC_ROOT"/lib/libunwind.so.1; do
  [ -f "$f" ] && llvm-strip -o "$root/usr/lib/${f##*/}" "$f"
done
true
for p in ${PROGRAMS:-d8}; do llvm-strip -o "$root/usr/bin/$p" "$B/$p"; done
for f in icudtl.dat snapshot_blob.bin; do [ -f "$B/$f" ] && cp "$B/$f" "$root/usr/bin/"; done
cp -a "$here/js/." "$root/js/"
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
for lib in ld-instantos.so libc.so libm.so libdl.so libpthread.so librt.so; do EXTRA="$EXTRA lib/mlibc/$lib:$MLIBC_ROOT/lib/$lib"; done
for t in ${EXTRA_TOOLS:-}; do EXTRA="$EXTRA bin/$t:$tree/build/net-tools/$t"; done
export SUITE_TAG=threads RUNNER_SRC="$OUT_DIR/runner_main.c" EXTRA_INITRD="$EXTRA" SUITE_DISK="$OUT_DIR/root.img" OUT_DIR
export QEMU_SMP="${QEMU_SMP:-4}" QEMU_MEM="${QEMU_MEM:-3G}" QEMU_TIMEOUT="${QEMU_TIMEOUT:-900}" QEMU_ACCEL="${QEMU_ACCEL:-kvm}" SKIP_CMAKE="${SKIP_CMAKE:-1}"
exec "$tree/tools/run-os-testsuite.sh"
