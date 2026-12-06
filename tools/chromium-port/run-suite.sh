#!/bin/bash
# Boots InstantOS (KVM on hippo by default) with a root disk holding
# content_shell (and headless_shell when built) and their data in
# /usr/lib/chromium, and runs commands there one
# after the other (tools/thread-suite/runner.c); passes if all exit 0.
#
#   run-suite.sh "/usr/lib/chromium/content_shell --run-web-tests /cr/hello.html" ...
#
#   PORT     Chromium's work directory (~/chromium-port)   OUT  out/instantos
#   DISK_MB  the disk's size (2560); QEMU_* as tools/run-os-testsuite.sh; OUT_DIR scratch and log
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../.." && pwd)"
: "${PORT:=$HOME/chromium-port}" "${OUT:=out/instantos}" "${DISK_MB:=2560}" "${OUT_DIR:=$PORT/suite}"
export MLIBC_ROOT="${MLIBC_ROOT:-$tree/build/mlibc-root}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
root="$OUT_DIR/root"
mkdir -p "$OUT_DIR"; rm -rf "$root"
bash "$here/stage.sh" "$root"
rm -f "$OUT_DIR/root.img"
truncate -s "${DISK_MB}M" "$OUT_DIR/root.img"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d "$root" "$OUT_DIR/root.img"

list=; for p in "$@"; do list="$list\"$p\","; done
# FONTCONFIG_FILE starts with web-test mode's FONTCONFIG_SYSROOT (content_shell's
# directory), so that mode takes it as it is; Ladybird's (the runner's) is not there.
printf '#define PROGRAMS %s\n#define PROGRAM_ENV "PATH=/bin:/usr/bin","HOME=/tmp","FONTCONFIG_FILE=/usr/lib/chromium/etc/fonts/fonts.conf"\n#include "%s"\n' "${list%,}" "$tree/tools/thread-suite/runner.c" > "$OUT_DIR/runner_main.c"
EXTRA=
for lib in ld-instantos.so libc.so libm.so libdl.so libpthread.so librt.so libresolv.so; do EXTRA="$EXTRA lib/mlibc/$lib:$MLIBC_ROOT/lib/$lib"; done
export SUITE_TAG=threads RUNNER_SRC="$OUT_DIR/runner_main.c" EXTRA_INITRD="$EXTRA" SUITE_DISK="$OUT_DIR/root.img" OUT_DIR
export QEMU_SMP="${QEMU_SMP:-4}" QEMU_MEM="${QEMU_MEM:-4G}" QEMU_TIMEOUT="${QEMU_TIMEOUT:-900}" QEMU_ACCEL="${QEMU_ACCEL:-kvm}" SKIP_CMAKE="${SKIP_CMAKE:-1}"
exec "$tree/tools/run-os-testsuite.sh"
