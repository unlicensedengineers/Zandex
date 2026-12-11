#!/usr/bin/env bash
# AF_NETLINK and generic netlink in the OS (plans/linux-drivers.md step 2):
# builds tools/linux-port/netlink-test.c against mlibc and runs it through the
# thread suite's runner. Passes with "[threads] SCORE ... fail=0". The test
# modules go on the disk's /drivers (IDRV_ON_DISK=1), so linux-genltest's
# family is there to check the layer's genetlink.
#   QEMU_ACCEL=kvm (hippo) or QEMU_WIN=1; OUT_DIR, BUILD_DIR as the suites'.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
OUT_DIR="${OUT_DIR:-$BUILD_DIR/netlink-check}"
MLIBC_ROOT="$BUILD_DIR/mlibc-root"
[ -f "$MLIBC_ROOT/lib/libc.so" ] || { echo "mlibc is not built (tools/build-mlibc.sh)" >&2; exit 2; }
mkdir -p "$OUT_DIR"
export PATH="/usr/lib/llvm-20/bin:$PATH"
CFLAGS="--target=x86_64-unknown-elf -fPIE -fno-stack-protector -O2 -nostdlibinc -isystem $MLIBC_ROOT/include -D_GNU_SOURCE -Wall"
LDFLAGS="--target=x86_64-unknown-elf -pie -nostdlib -fuse-ld=lld -L$MLIBC_ROOT/lib -Wl,--dynamic-linker,/lib/mlibc/ld-instantos.so -Wl,-rpath,/lib/mlibc $MLIBC_ROOT/lib/crt1.o"
clang $CFLAGS -c "$ROOT/tools/linux-port/netlink-test.c" -o "$OUT_DIR/netlink-test.o"
clang $LDFLAGS -o "$OUT_DIR/netlink-test" "$OUT_DIR/netlink-test.o" -lc
EXTRA="bin/netlink-test:$OUT_DIR/netlink-test"
for lib in ld-instantos.so libc.so libm.so libdl.so libpthread.so librt.so; do
  [ -f "$MLIBC_ROOT/lib/$lib" ] && EXTRA="$EXTRA lib/mlibc/$lib:$MLIBC_ROOT/lib/$lib"
done
printf '#define PROGRAMS %s\n#include "%s"\n' '"/bin/netlink-test"' "$ROOT/tools/thread-suite/runner.c" > "$OUT_DIR/runner_main.c"
IDRV_ON_DISK="${IDRV_ON_DISK:-1}" SUITE_TAG=threads RUNNER_SRC="$OUT_DIR/runner_main.c" EXTRA_INITRD="$EXTRA" BUILD_DIR="$BUILD_DIR" OUT_DIR="$OUT_DIR" \
QEMU_SMP="${QEMU_SMP:-2}" QEMU_TIMEOUT="${QEMU_TIMEOUT:-300}" exec "$ROOT/tools/run-os-testsuite.sh"
