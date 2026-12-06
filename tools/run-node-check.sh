#!/usr/bin/env bash
# Node.js inside InstantOS (Git Bash on Windows; QEMU with WHPX): boots
# build/iboot.iso with an empty ext4 root and tools/node-port/autorun.sh as
# /autorun.sh, which gets node from the real Store (so also its dependency
# libcxx), runs tools/node-port/js and installs a package with npm. Passes
# only with "NODECHECK SCORE ... fail=0". QEMU_DISPLAY=none for headless.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$ROOT/build/node-check"
mkdir -p "$OUT"
[ -f "$ROOT/build/iboot.iso" ] || { echo "missing build/iboot.iso" >&2; exit 2; }

MSYS_NO_PATHCONV=1 wsl -e bash -c '
set -e
cd /mnt/d/projects/InstantOS
w=$(mktemp -d ~/node-check.XXXXXX); trap "rm -rf $w" EXIT
mkdir -p $w/stage/nodetest $w/stage/tmp $w/stage/root $w/stage/usr $w/stage/Apps
cp tools/node-port/autorun.sh $w/stage/autorun.sh
cp tools/node-port/js/*.js $w/stage/nodetest/
truncate -s 1536M $w/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w/stage $w/disk.img
mkdir -p build/node-check; cp $w/disk.img build/node-check/node-check.img
' || exit 1

cd "$OUT"
cp "$ROOT/build/iboot.iso" iboot.iso
QEMU_SMP="${QEMU_SMP:-2}" QEMU_MEM="${QEMU_MEM:-3G}" STOP_MARKER=NODECHECK_DONE \
QEMU_EXTRA="-device virtio-net-pci,disable-legacy=on,disable-modern=off,netdev=net0 -netdev user,id=net0 -fw_cfg name=opt/instantos/autologin,string=root" \
  bash "$ROOT/tools/gcc-selfhost/run-image-win.sh" iboot.iso node-check.img serial.log NODECHECK_DONE \
    "${CHECK_TIMEOUT:-600}" > runner.out 2>&1
grep -a "NODECHECK\|NODETEST" serial.log
grep -aq "NODECHECK SCORE .* fail=0" serial.log
