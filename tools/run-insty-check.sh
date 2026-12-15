#!/usr/bin/env bash
# Insty inside Zandex (Git Bash on Windows; QEMU with WHPX): boots
# build/iboot.iso with an ext4 root holding the Store item of
# tools/build-insty.sh under /usr (build/insty/item, built on hippo and copied
# down), Insty's test corpus and tools/insty-port/autorun.sh as /autorun.sh,
# which compiles and runs a std::io/fs/os program, the whole corpus and a cloud
# project in the OS. FROM_STORE=1 leaves Insty off the disk, so the guest gets
# it from the real Store first. INSTY_SRC is the Insty Compiler checkout (for
# tests/corpus). Passes only with "INSTYCHECK SCORE ... fail=0".
# QEMU_DISPLAY=none for headless.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
INSTY_SRC="${INSTY_SRC:-$ROOT/../Insty/Compiler}"
OUT="$ROOT/build/insty-check"
mkdir -p "$OUT"
[ -f "$ROOT/build/iboot.iso" ] || { echo "missing build/iboot.iso" >&2; exit 2; }
[ -d "$INSTY_SRC/tests/corpus/cases" ] || { echo "no Insty corpus in $INSTY_SRC" >&2; exit 2; }
[ -n "${FROM_STORE:-}" ] || [ -f "$ROOT/build/insty/item/files/lib/insty/insty" ] || {
  echo "run tools/build-insty.sh on hippo and copy build/insty/item down first" >&2; exit 2; }

CORPUS="$(cd "$INSTY_SRC/tests/corpus" && pwd -W)"
MSYS_NO_PATHCONV=1 wsl -e env FROM_STORE="${FROM_STORE:-}" CORPUS="$CORPUS" \
  ROOTW="$(cd "$ROOT" && pwd -W)" bash -c '
set -e
cd "$(wslpath -u "$ROOTW")"
CORPUS="$(wslpath -u "$CORPUS")"
w=$(mktemp -d ~/insty-check.XXXXXX); trap "rm -rf $w" EXIT
mkdir -p $w/stage/instytest/corpus $w/stage/tmp $w/stage/root $w/stage/usr/bin $w/stage/Apps $w/stage/work
[ -n "$FROM_STORE" ] || cp -r build/insty/item/files/. $w/stage/usr/
cp tools/insty-port/autorun.sh $w/stage/autorun.sh
cp tools/insty-port/hello.ins tools/insty-port/probe.ins $w/stage/instytest/
cp -r "$CORPUS/cases" "$CORPUS/generated" $w/stage/instytest/corpus/
find $w/stage/instytest -type f -exec chmod 644 {} +
chmod 755 $w/stage/usr/bin/* $w/stage/usr/lib/insty/insty 2>/dev/null || true
truncate -s 1G $w/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w/stage $w/disk.img
mkdir -p build/insty-check; cp --sparse=always $w/disk.img build/insty-check/insty-check.img
' || exit 1

cd "$OUT"
cp "$ROOT/build/iboot.iso" iboot.iso
QEMU_SMP="${QEMU_SMP:-4}" QEMU_MEM="${QEMU_MEM:-2G}" STOP_MARKER=INSTYCHECK_DONE \
QEMU_EXTRA="-device virtio-net-pci,disable-legacy=on,disable-modern=off,netdev=net0 -netdev user,id=net0 -fw_cfg name=opt/instantos/autologin,string=root" \
  bash "$ROOT/tools/gcc-selfhost/run-image-win.sh" iboot.iso insty-check.img serial.log INSTYCHECK_DONE \
    "${CHECK_TIMEOUT:-2400}" > runner.out 2>&1
grep -a "INSTYCHECK\|INSTYCASE\|INSTYCORPUS\|INSTYOUT" serial.log
grep -aq "INSTYCHECK SCORE .* fail=0" serial.log
