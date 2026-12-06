#!/usr/bin/env bash
# Chromium from the real Store inside InstantOS (Git Bash on Windows; QEMU
# with WHPX): boots build/iboot.iso with an empty ext4 root whose /autorun.sh
# (tools/chromium-port/store-check/autorun.sh) installs the chromium app and
# starts it, as root. Screendumps land in build/chromium-check (page.ppm,
# site.ppm). Passes only with "CRCHECK SCORE ... fail=0". QEMU_DISPLAY=none
# for headless.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$ROOT/build/chromium-check"
PORT="${QMP_PORT:-45471}"
mkdir -p "$OUT"
[ -f "$ROOT/build/iboot.iso" ] || { echo "missing build/iboot.iso" >&2; exit 2; }

MSYS_NO_PATHCONV=1 wsl -e bash -c '
set -e
cd /mnt/d/projects/InstantOS
w=$(mktemp -d ~/chromium-check.XXXXXX); trap "rm -rf $w" EXIT
mkdir -p $w/stage/crcheck $w/stage/tmp $w/stage/root $w/stage/usr $w/stage/Apps
cp tools/chromium-port/store-check/autorun.sh $w/stage/autorun.sh
cp tools/chromium-port/store-check/page.html $w/stage/crcheck/
truncate -s 2560M $w/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w/stage $w/disk.img
mkdir -p build/chromium-check; cp $w/disk.img build/chromium-check/chromium-check.img
' || exit 1

cd "$OUT"
rm -f serial.log page.ppm site.ppm
cp "$ROOT/build/iboot.iso" iboot.iso
python.exe "$(cygpath -w "$ROOT/tools/chromium-port/store-check/shots.py")" serial.log "$PORT" "$(cygpath -w "$OUT")" > shots.out 2>&1 &
shots=$!
QEMU_SMP="${QEMU_SMP:-2}" QEMU_MEM="${QEMU_MEM:-4G}" STOP_MARKER=CRCHECK_DONE \
QEMU_EXTRA="-device virtio-net-pci,disable-legacy=on,disable-modern=off,netdev=net0 -netdev user,id=net0 -fw_cfg name=opt/instantos/autologin,string=root -qmp tcp:127.0.0.1:$PORT,server,nowait" \
  bash "$ROOT/tools/gcc-selfhost/run-image-win.sh" iboot.iso chromium-check.img serial.log CRCHECK_DONE \
    "${CHECK_TIMEOUT:-1800}" > runner.out 2>&1
sleep 3; kill $shots 2>/dev/null; wait $shots 2>/dev/null
cat shots.out
grep -a "CRCHECK" serial.log
grep -aq "CRCHECK SCORE .* fail=0" serial.log
