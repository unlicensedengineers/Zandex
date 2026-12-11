#!/bin/bash
# Boots Zandex (KVM on hippo by default) with a root disk that holds the JDK
# (/usr/lib/jvm/java-21, from tools/build-jdk.sh), the shared C++ library and
# the Java programs of tools/jdk-port/java (/java), and runs commands there one
# after the other; passes if all exit 0 ("[threads] SCORE ... fail=0").
#
#   tools/jdk-port/run-suite.sh "/usr/lib/jvm/java-21/bin/java -version" ...
#
#   JDK      the image; ~/jdk-port/build/images/jdk
#   DISK_MB  the disk's size (1024); QEMU_* as tools/run-os-testsuite.sh; OUT_DIR scratch and log
#   EXTRA_ROOT  a directory whose contents are copied onto the disk's root too
#   JDK_DIR  where on the disk the JDK goes (/usr/lib/jvm/java-21)
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../.." && pwd)"
: "${JDK:=$HOME/jdk-port/build/images/jdk}" "${DISK_MB:=1024}" "${OUT_DIR:=$HOME/jdk-port/suite}"
export MLIBC_ROOT="${MLIBC_ROOT:-$tree/build/mlibc-root}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
[ -x "$JDK/bin/java" ] || { echo "no JDK at $JDK (tools/build-jdk.sh)" >&2; exit 2; }
root="$OUT_DIR/root"
mkdir -p "$OUT_DIR"; rm -rf "$root"
mkdir -p "$root"/{usr/bin,usr/lib/jvm,etc,tmp,bin,lib,dev,proc,sys,java}
for f in "$MLIBC_ROOT"/lib/libc++.so.1 "$MLIBC_ROOT"/lib/libc++abi.so.1 "$MLIBC_ROOT"/lib/libunwind.so.1; do
  llvm-strip -o "$root/usr/lib/${f##*/}" "$f"
done
cp -a "$JDK" "$root${JDK_DIR:-/usr/lib/jvm/java-21}"
cp -a "$here/java/." "$root/java/"
if [ -n "${EXTRA_ROOT:-}" ]; then cp -a "$EXTRA_ROOT/." "$root/"; fi
echo "InstantOS ext4 in-OS test seed" > "$root/readme.txt"   # what the kernel's ext4 self-test reads
rm -f "$OUT_DIR/root.img"
truncate -s "${DISK_MB}M" "$OUT_DIR/root.img"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d "$root" "$OUT_DIR/root.img"

list=; for p in "$@"; do list="$list\"$p\","; done
printf '#define PROGRAMS %s\n#include "%s"\n' "${list%,}" "$tree/tools/thread-suite/runner.c" > "$OUT_DIR/runner_main.c"
EXTRA=
for lib in ld-instantos.so libc.so libm.so libdl.so libpthread.so librt.so; do EXTRA="$EXTRA lib/mlibc/$lib:$MLIBC_ROOT/lib/$lib"; done
export SUITE_TAG=threads RUNNER_SRC="$OUT_DIR/runner_main.c" EXTRA_INITRD="$EXTRA" SUITE_DISK="$OUT_DIR/root.img" OUT_DIR
export QEMU_SMP="${QEMU_SMP:-4}" QEMU_MEM="${QEMU_MEM:-3G}" QEMU_TIMEOUT="${QEMU_TIMEOUT:-900}" QEMU_ACCEL="${QEMU_ACCEL:-kvm}" SKIP_CMAKE="${SKIP_CMAKE:-1}"
exec "$tree/tools/run-os-testsuite.sh"
