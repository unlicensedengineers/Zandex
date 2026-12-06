#!/usr/bin/env bash
# ncurses and readline inside InstantOS (Git Bash on Windows; QEMU with WHPX):
# boots build/iboot.iso with an ext4 root holding the Store items of
# tools/build-ncurses.sh and tools/build-lua.sh under /usr, the test programs
# of tools/ncurses-port (built here against the sysroot) and its autorun.sh as
# /autorun.sh. The programs run on a pseudo-terminal with keys typed at them
# (ptyrun): a curses screen (keys, colours, scrolling, a resize), a readline
# prompt, lua's prompt, and the commands (tput, clear, infocmp, tic, toe).
# FROM_STORE=1 leaves the items off the disk, so the guest gets them from the
# real Store first; WITH_GCC=1 also gets gcc there (80 MB) and compiles the
# test programs in the OS. Passes only with "NCCHECK SCORE ... fail=0";
# "GAP:" lines are known shortcomings. QEMU_DISPLAY=none for headless.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$ROOT/build/ncurses-check"
mkdir -p "$OUT"
ISO="${ISO:-$ROOT/build/iboot.iso}"   # ISO=... boots another system image
[ -f "$ISO" ] || { echo "missing $ISO" >&2; exit 2; }
[ -f "$ROOT/build/ncurses/item/files/bin/tput" ] || { echo "run tools/build-ncurses.sh first (WSL)" >&2; exit 2; }

MSYS_NO_PATHCONV=1 wsl -e env FROM_STORE="${FROM_STORE:-}" WITH_GCC="${WITH_GCC:-}" bash -c '
set -e
export PATH=/usr/lib/llvm-20/bin:/usr/sbin:/usr/bin:/sbin:/bin
cd /mnt/d/projects/InstantOS
w=$(mktemp -d ~/ncurses-check.XXXXXX); trap "rm -rf $w" EXIT
mkdir -p $w/stage/nctest $w/stage/tmp $w/stage/root $w/stage/usr/bin $w/stage/Apps $w/stage/work
if [ -z "$FROM_STORE" ]; then
  cp -r build/ncurses/item/files/. build/readline/item/files/. $w/stage/usr/
  [ ! -d build/lua/item ] || cp -r build/lua/item/files/. $w/stage/usr/
fi
S=build/mlibc-root
CF="--target=x86_64-unknown-elf -ffreestanding -fPIE -fno-stack-protector -O1 -Wall -nostdlibinc -isystem $S/include -D_GNU_SOURCE"
LF="--target=x86_64-unknown-elf -pie -nostdlib -fuse-ld=lld -L$S/lib -Wl,--dynamic-linker,/lib/mlibc/ld-instantos.so -Wl,-rpath,/lib/mlibc $S/lib/crt1.o"
clang $CF $LF tools/ncurses-port/ptyrun.c -lc -o $w/stage/nctest/ptyrun
clang $CF $LF tools/ncurses-port/nc-demo.c -l:libpanelw.a -l:libncursesw.a -lc -o $w/stage/nctest/nc-demo
clang $CF $LF tools/ncurses-port/rl-demo.c -l:libreadline.a -l:libncursesw.a -lc -o $w/stage/nctest/rl-demo
cp tools/ncurses-port/*.keys tools/ncurses-port/myterm.ti tools/ncurses-port/nc-demo.c tools/ncurses-port/rl-demo.c $w/stage/nctest/
cp tools/ncurses-port/autorun.sh $w/stage/autorun.sh
[ -z "$WITH_GCC" ] || touch $w/stage/nctest/with-gcc
find $w/stage -type f -exec chmod 644 {} +
chmod 755 $w/stage/usr/bin/* $w/stage/nctest/ptyrun $w/stage/nctest/nc-demo $w/stage/nctest/rl-demo 2>/dev/null || true
truncate -s 1G $w/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w/stage $w/disk.img
mkdir -p build/ncurses-check; cp --sparse=always $w/disk.img build/ncurses-check/ncurses-check.img
' || exit 1

cd "$OUT"
cp "$ISO" iboot.iso
QEMU_SMP="${QEMU_SMP:-2}" QEMU_MEM="${QEMU_MEM:-2G}" STOP_MARKER=NCCHECK_DONE \
QEMU_EXTRA="-device virtio-net-pci,disable-legacy=on,disable-modern=off,netdev=net0 -netdev user,id=net0 -fw_cfg name=opt/instantos/autologin,string=root" \
  bash "$ROOT/tools/gcc-selfhost/run-image-win.sh" iboot.iso ncurses-check.img serial.log NCCHECK_DONE \
    "${CHECK_TIMEOUT:-$([ -n "${WITH_GCC:-}" ] && echo 1200 || echo 300)}" > runner.out 2>&1
grep -a "NCCHECK\|NCOUT\|GAP:" serial.log
grep -aq "NCCHECK SCORE .* fail=0" serial.log
