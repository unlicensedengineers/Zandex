#!/usr/bin/env bash
# The Terminal as an xterm, in the OS (Git Bash on Windows; QEMU with WHPX):
# makes an ext4 root with the scripts of tools/terminal-check/t, its
# tty-helper and the curses demo of tools/ncurses-port (built in WSL against
# the sysroot; needs tools/build-ncurses.sh's libraries there) as /t, boots
# build/iboot.iso on it and runs tools/terminal-check/check.py on Windows'
# Python, which opens the Terminal and checks what the scripts draw (on
# screendumps) and read (in the serial log). Passes only with
# "[terminal-check] SCORE ... fail=0". Screendumps and the log land in
# build/terminal-check. ISO=... boots another image. The emulator alone:
# outside/iUserApps/terminal/test/compare.sh (WSL).
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$ROOT/build/terminal-check"
QEMU_DIR="${QEMU_DIR:-/c/Program Files/qemu}"
ISO="${ISO:-$ROOT/build/iboot.iso}"
[ -f "$ISO" ] || { echo "missing $ISO" >&2; exit 2; }
[ -f "$ROOT/build/mlibc-root/lib/libncursesw.a" ] || { echo "run tools/build-ncurses.sh first (WSL)" >&2; exit 2; }
mkdir -p "$OUT"
rm -f "$OUT"/terminal-*.ppm

MSYS_NO_PATHCONV=1 wsl -e bash -c '
set -e
export PATH=/usr/lib/llvm-20/bin:/usr/sbin:/usr/bin:/sbin:/bin
cd /mnt/d/projects/InstantOS
w=$(mktemp -d ~/terminal-check.XXXXXX); trap "rm -rf $w" EXIT
mkdir -p $w/stage/t $w/stage/tmp $w/stage/root
S=build/mlibc-root
CF="--target=x86_64-unknown-elf -ffreestanding -fPIE -fno-stack-protector -O1 -Wall -nostdlibinc -isystem $S/include -D_GNU_SOURCE"
LF="--target=x86_64-unknown-elf -pie -nostdlib -fuse-ld=lld -L$S/lib -Wl,--dynamic-linker,/lib/mlibc/ld-instantos.so -Wl,-rpath,/lib/mlibc $S/lib/crt1.o"
clang $CF $LF tools/terminal-check/tty-helper.c -lc -o $w/stage/t/tty-helper
clang $CF $LF tools/ncurses-port/nc-demo.c -l:libpanelw.a -l:libncursesw.a -lc -o $w/stage/t/nc-demo
cp tools/terminal-check/t/* $w/stage/t/
sed -i "s/\r$//" $w/stage/t/colours $w/stage/t/alt $w/stage/t/region $w/stage/t/keys $w/stage/t/report $w/stage/t/demo $w/stage/t/unicode $w/stage/t/notepad $w/stage/t/scroll $w/stage/t/mouse
chmod 755 $w/stage/t/*
truncate -s 256M $w/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w/stage $w/disk.img
mkdir -p build/terminal-check; cp --sparse=always $w/disk.img build/terminal-check/terminal-check.img
' || exit 1

cp "$ISO" "$OUT/iboot.iso"
cd "$OUT"
python.exe "$(cygpath -w "$ROOT/tools/terminal-check/check.py")" --qemu "$(cygpath -w "$QEMU_DIR/qemu-system-x86_64.exe")" \
  --firmware "$(cygpath -w "$QEMU_DIR/share")" --iso iboot.iso --disk terminal-check.img --out . --whpx
