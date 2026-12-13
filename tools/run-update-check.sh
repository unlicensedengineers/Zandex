#!/usr/bin/env bash
# System updates inside Zandex (Git Bash on Windows; QEMU with WHPX): boots
# build/iboot.iso with an ext4 root whose /autorun.sh
# (tools/update-check/autorun.sh) runs zupdate and update-manager against a
# fake release server (tools/update-check/make-test-release.py: release B,
# with a patch, a whole file, a new and a removed file; a tampered list and an
# older one) served by Windows' Python on 10.0.2.2:18480. The disk is an
# installed root (stage-installed.py); the second start must install the
# update in the kernel (phase2.sh), the third go back (phase3.sh). The test release key
# is made in WSL and put in the disk's /config/update.conf. Passes only with
# "UPDCHECK SCORE ... fail=0". QEMU_DISPLAY=none for headless.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$ROOT/build/update-check"
mkdir -p "$OUT"
[ -f "$ROOT/build/iboot.iso" ] && [ -f "$ROOT/build/system-manifest" ] || { echo "build the ISO first" >&2; exit 2; }

MSYS_NO_PATHCONV=1 wsl.exe -d Ubuntu --exec bash -lc '
set -e
cd /mnt/d/projects/InstantOS
zstd=${ZSTD:-$HOME/zstd-host/programs/zstd}
w=$(mktemp -d ~/update-check.XXXXXX); trap "rm -rf $w" EXIT
openssl genpkey -algorithm ed25519 -out $w/key.pem 2>/dev/null
openssl pkey -in $w/key.pem -pubout -out $w/pub.pem
rm -rf build/update-check/srv
python3 tools/update-check/make-test-release.py build build/update-check/srv $w/key.pem $zstd
mkdir -p $w/stage/config $w/stage/updtest $w/stage/tmp $w/stage/root
cp tools/update-check/autorun.sh $w/stage/autorun.sh
cp $w/pub.pem $w/stage/config/test-release-key.pem
printf "url=http://10.0.2.2:18480/good\nkey=/config/test-release-key.pem\n" > $w/stage/config/update.conf
cp build/update-check/srv/expect build/update-check/srv/expect-old tools/update-check/phase2.sh tools/update-check/phase3.sh $w/stage/updtest/
python3 tools/update-check/stage-installed.py build $w/stage
rm -f $w/disk.img; truncate -s 3G $w/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w/stage $w/disk.img
cp $w/disk.img build/update-check/update-check.img
' || exit 1

cd "$OUT"
cp "$ROOT/build/iboot.iso" iboot.iso
rm -f server.pid
python.exe -u "$(cygpath -w "$ROOT/tools/update-check/serve.py")" "$(cygpath -w "$OUT/srv")" 18480 server.pid > server.log 2>&1 &
stop_server() { [ -f server.pid ] && taskkill //F //PID "$(cat server.pid)" >/dev/null 2>&1; rm -f server.pid; }
trap stop_server EXIT

QEMU_SMP="${QEMU_SMP:-2}" QEMU_MEM="${QEMU_MEM:-2G}" STOP_MARKER=UPDCHECK_DONE \
QEMU_EXTRA="-device virtio-net-pci,disable-legacy=on,disable-modern=off,netdev=net0 -netdev user,id=net0 -fw_cfg name=opt/instantos/autologin,string=root" \
  bash "$ROOT/tools/gcc-selfhost/run-image-win.sh" iboot.iso update-check.img serial.log UPDCHECK_DONE \
    "${CHECK_TIMEOUT:-400}" > runner.out 2>&1
stop_server
# the second start installs it (the kernel), the third goes back
for phase in 2 3; do
  SKIP_COPY=1 QEMU_SMP="${QEMU_SMP:-2}" QEMU_MEM="${QEMU_MEM:-2G}" STOP_MARKER=UPDCHECK${phase}_DONE \
  QEMU_EXTRA="-fw_cfg name=opt/instantos/autologin,string=root" \
    bash "$ROOT/tools/gcc-selfhost/run-image-win.sh" iboot.iso update-check.img serial$phase.log UPDCHECK${phase}_DONE \
      "${CHECK_TIMEOUT:-400}" > runner$phase.out 2>&1
done
patch="$(cat srv/patchname)"
# the patch was used for kernel.map, not its whole object
pass_extra=0
if grep -q "GET /good/patches/$patch" server.log && ! grep -q "GET /good/objects/.*$(cut -d- -f2 srv/patchname | cut -d. -f1)" server.log; then
  echo "UPDCHECK PASS: kernel.map came as a patch (host side)"
else
  echo "UPDCHECK FAIL: kernel.map did not come as a patch (host side)"; pass_extra=1
fi
grep -a "UPDCHECK" serial.log serial2.log serial3.log | sed 's/^[^:]*://'
grep -aq "UPDCHECK SCORE .* fail=0" serial.log && grep -aq "UPDCHECK SCORE2 .* fail=0" serial2.log &&
  grep -aq "UPDCHECK SCORE3 .* fail=0" serial3.log && [ $pass_extra = 0 ]
