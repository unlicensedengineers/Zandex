#!/usr/bin/env bash
# Screen capture checked in the OS (Git Bash on Windows; QEMU with WHPX):
# boots build/iboot.iso on an empty ext4 root and runs
# tools/capture-check/check.py on Windows' Python (the question, a frame of
# the screen and of a window against QEMU's screendump, idle cost, the
# taskbar's sharing button and Stop, frames a second with the cube turning).
# Passes only with "[capture] SCORE ... fail=0". Output in build/capture-check.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$ROOT/build/capture-check"
QEMU_DIR="${QEMU_DIR:-/c/Program Files/qemu}"
ISO="${ISO:-$ROOT/build/iboot.iso}"
[ -f "$ISO" ] || { echo "missing $ISO" >&2; exit 2; }
mkdir -p "$OUT"
rm -f "$OUT"/cap-*.ppm "$OUT"/disk-*
cp "$ISO" "$OUT/iboot.iso"
MSYS_NO_PATHCONV=1 wsl -e bash -c '
set -e
cd /mnt/d/projects/InstantOS/build/capture-check
rm -f disk.img; truncate -s 512M disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 disk.img' || exit 1
cd "$OUT"
python.exe "$(cygpath -w "$ROOT/tools/capture-check/check.py")" --qemu "$(cygpath -w "$QEMU_DIR/qemu-system-x86_64.exe")" \
  --firmware "$(cygpath -w "$QEMU_DIR/share")" --iso iboot.iso --disk disk.img --out . --whpx "$@"
