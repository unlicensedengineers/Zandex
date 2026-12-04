#!/usr/bin/env bash
# Lua inside InstantOS (Git Bash on Windows; QEMU with WHPX): boots
# build/iboot.iso with an ext4 root holding the Store item of
# tools/build-lua.sh under /usr and tools/lua-port/autorun.sh as /autorun.sh,
# which runs lua and luac (tools/lua-port/suite.lua: the libraries, files,
# pipes, modules). FROM_STORE=1 leaves Lua off the disk, so the guest gets it
# from the real Store first. Passes only with "LUACHECK SCORE ... fail=0".
# QEMU_DISPLAY=none for headless.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$ROOT/build/lua-check"
mkdir -p "$OUT"
[ -f "$ROOT/build/iboot.iso" ] || { echo "missing build/iboot.iso" >&2; exit 2; }
[ -n "${FROM_STORE:-}" ] || [ -f "$ROOT/build/lua/item/files/bin/lua" ] || { echo "run tools/build-lua.sh first (WSL)" >&2; exit 2; }

MSYS_NO_PATHCONV=1 wsl -e env FROM_STORE="${FROM_STORE:-}" bash -c '
set -e
cd /mnt/d/projects/InstantOS
w=$(mktemp -d ~/lua-check.XXXXXX); trap "rm -rf $w" EXIT
mkdir -p $w/stage/luatest $w/stage/tmp $w/stage/root $w/stage/usr/share/lua/5.4 $w/stage/Apps
[ -n "$FROM_STORE" ] || cp -r build/lua/item/files/. $w/stage/usr/
cp tools/lua-port/autorun.sh $w/stage/autorun.sh
cp tools/lua-port/suite.lua tools/lua-port/fib.lua $w/stage/luatest/
echo "return { answer = 42 }" > $w/stage/usr/share/lua/5.4/checkmod.lua
chmod 755 $w/stage/usr/bin/* 2>/dev/null || true
truncate -s 256M $w/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w/stage $w/disk.img
mkdir -p build/lua-check; cp $w/disk.img build/lua-check/lua-check.img
' || exit 1

cd "$OUT"
cp "$ROOT/build/iboot.iso" iboot.iso
QEMU_SMP="${QEMU_SMP:-2}" QEMU_MEM="${QEMU_MEM:-2G}" STOP_MARKER=LUACHECK_DONE \
QEMU_EXTRA="-device virtio-net-pci,disable-legacy=on,disable-modern=off,netdev=net0 -netdev user,id=net0 -fw_cfg name=opt/instantos/autologin,string=root" \
  bash "$ROOT/tools/gcc-selfhost/run-image-win.sh" iboot.iso lua-check.img serial.log LUACHECK_DONE \
    "${CHECK_TIMEOUT:-300}" > runner.out 2>&1
grep -a "LUACHECK" serial.log
grep -aq "LUACHECK SCORE .* fail=0" serial.log
