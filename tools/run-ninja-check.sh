#!/usr/bin/env bash
# Ninja inside InstantOS (Git Bash on Windows; QEMU with WHPX): boots
# build/iboot.iso with an ext4 root holding the Store item of
# tools/build-ninja.sh under /usr, Ninja's own unit tests (build/ninja/ninja_test)
# and tools/ninja-port/autorun.sh as /autorun.sh, which builds the small
# projects of tools/ninja-port (parallel jobs, pools, restat, response files,
# failures, the tools). FROM_STORE=1 leaves Ninja off the disk, so the guest
# gets it from the real Store first; WITH_GCC=1 also gets gcc there (80 MB) and
# builds a C project with header dependencies. Passes only with
# "NINJACHECK SCORE ... fail=0". QEMU_DISPLAY=none for headless.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$ROOT/build/ninja-check"
mkdir -p "$OUT"
[ -f "$ROOT/build/iboot.iso" ] || { echo "missing build/iboot.iso" >&2; exit 2; }
[ -n "${FROM_STORE:-}" ] || [ -f "$ROOT/build/ninja/item/files/bin/ninja" ] || { echo "run tools/build-ninja.sh first (WSL)" >&2; exit 2; }

MSYS_NO_PATHCONV=1 wsl -e env FROM_STORE="${FROM_STORE:-}" WITH_GCC="${WITH_GCC:-}" bash -c '
set -e
cd /mnt/d/projects/InstantOS
w=$(mktemp -d ~/ninja-check.XXXXXX); trap "rm -rf $w" EXIT
mkdir -p $w/stage/ninjatest $w/stage/tmp $w/stage/root $w/stage/usr/bin $w/stage/Apps $w/stage/work
[ -n "$FROM_STORE" ] || cp -r build/ninja/item/files/. $w/stage/usr/
cp tools/ninja-port/autorun.sh $w/stage/autorun.sh
cp -r tools/ninja-port/proj tools/ninja-port/fail tools/ninja-port/par tools/ninja-port/many tools/ninja-port/cproj $w/stage/ninjatest/
[ ! -f build/ninja/ninja_test ] || cp build/ninja/ninja_test $w/stage/ninjatest/
[ -z "$WITH_GCC" ] || touch $w/stage/ninjatest/with-gcc
chmod 755 $w/stage/usr/bin/* $w/stage/ninjatest/ninja_test 2>/dev/null || true
find $w/stage/ninjatest -type f ! -name ninja_test -exec chmod 644 {} +
truncate -s 1G $w/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w/stage $w/disk.img
mkdir -p build/ninja-check; cp --sparse=always $w/disk.img build/ninja-check/ninja-check.img
' || exit 1

cd "$OUT"
cp "$ROOT/build/iboot.iso" iboot.iso
QEMU_SMP="${QEMU_SMP:-4}" QEMU_MEM="${QEMU_MEM:-2G}" STOP_MARKER=NINJACHECK_DONE \
QEMU_EXTRA="-device virtio-net-pci,disable-legacy=on,disable-modern=off,netdev=net0 -netdev user,id=net0 -fw_cfg name=opt/instantos/autologin,string=root" \
  bash "$ROOT/tools/gcc-selfhost/run-image-win.sh" iboot.iso ninja-check.img serial.log NINJACHECK_DONE \
    "${CHECK_TIMEOUT:-900}" > runner.out 2>&1
grep -a "NINJACHECK\|NINJAUNIT\|NINJAOUT" serial.log
grep -aq "NINJACHECK SCORE .* fail=0" serial.log
