#!/usr/bin/env bash
# The store command inside InstantOS (Git Bash on Windows; QEMU with WHPX):
# boots build/iboot.iso with an ext4 root whose /autorun.sh
# (tools/store/os-check/autorun.sh) installs, rates and removes test items as
# root from tools/store/server.py running on Windows' Python (10.0.2.2 to the
# guest). The keys, items and disk are made in WSL. Passes only with
# "STORECHECK SCORE ... fail=0". QEMU_DISPLAY=none for headless.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && cd .. && pwd)"
OUT="$ROOT/build/store-check"
mkdir -p "$OUT"
[ -f "$ROOT/build/iboot.iso" ] || { echo "missing build/iboot.iso" >&2; exit 2; }

wsl -e bash -lc '
set -e
cd /mnt/d/projects/InstantOS
w=$(mktemp -d ~/store-check.XXXXXX); trap "rm -rf $w" EXIT
bash tools/store/make-keys.sh $w/keys 10.0.2.2 >/dev/null
bash tools/store/make-keys.sh $w/other 10.0.2.2 >/dev/null
item() { mkdir -p $w/items/$1/files; printf "kind=%s\nname=%s\nversion=1.0\nsummary=Test item %s\ncategory=Tests\npublisher=InstantOS\nlicense=MIT\n" $2 $1 $1 > $w/items/$1/meta; [ -z "${3:-}" ] || echo "depends=$3" >> $w/items/$1/meta; }
item liba package;      mkdir -p $w/items/liba/files/lib $w/items/liba/files/share; echo a1 > $w/items/liba/files/lib/liba.txt
head -c 6000000 /dev/urandom > $w/items/liba/files/share/big.bin
item tool package liba; mkdir -p $w/items/tool/files/bin; printf "#!/bin/sh\necho tool 1\n" > $w/items/tool/files/bin/tool; chmod +x $w/items/tool/files/bin/tool
item hello app tool;    mkdir -p $w/items/hello/files/Hello; echo "{}" > $w/items/hello/files/Hello/app.json
item nic driver;        echo not-a-module > $w/items/nic/files/nic.idrv
rm -rf build/store-check/root; python3 tools/store/publish.py --items $w/items --out build/store-check/root --key $w/keys/signing.key
cp $w/keys/server.pem $w/keys/server.key build/store-check/
mkdir -p $w/stage/storetest $w/stage/tmp $w/stage/root $w/stage/Apps   # an installed root has /Apps; without it /Apps is only a listing
cp tools/store/os-check/autorun.sh $w/stage/autorun.sh
cp $w/keys/public/store-ca.pem $w/keys/public/store-key.pem $w/stage/storetest/
cp $w/other/public/store-key.pem $w/stage/storetest/other-key.pem
sha256sum < $w/items/liba/files/share/big.bin | cut -d" " -f1 > $w/stage/storetest/big.sha256
rm -f $w/disk.img; truncate -s 512M $w/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w/stage $w/disk.img
cp $w/disk.img build/store-check/store-check.img
' || exit 1

cd "$OUT"
cp "$ROOT/build/iboot.iso" iboot.iso
rm -f server.pid
python.exe "$(cygpath -w "$ROOT/tools/store/server.py")" --root root --cert server.pem --key server.key \
  --port 18443 --bind 127.0.0.1 --pidfile server.pid 2> server.log &
trap '[ -f server.pid ] && taskkill //F //PID "$(cat server.pid)" >/dev/null 2>&1' EXIT

QEMU_SMP="${QEMU_SMP:-2}" QEMU_MEM="${QEMU_MEM:-2G}" STOP_MARKER=STORECHECK_DONE \
QEMU_EXTRA="-device virtio-net-pci,disable-legacy=on,disable-modern=off,netdev=net0 -netdev user,id=net0 -fw_cfg name=opt/instantos/autologin,string=root" \
  bash "$ROOT/tools/gcc-selfhost/run-image-win.sh" iboot.iso store-check.img serial.log STORECHECK_DONE \
    "${CHECK_TIMEOUT:-300}" > runner.out 2>&1
grep -a "STORECHECK" serial.log
grep -aq "STORECHECK SCORE .* fail=0" serial.log
