#!/usr/bin/env bash
# Tiles played in the OS (Git Bash on Windows; QEMU with WHPX): boots
# build/iboot.iso live and runs tools/tiles-check/check.py on Windows' Python,
# which starts the game from the start menu and checks every move on screen
# against the rules. Passes only with "[tiles-check] SCORE ... fail=0".
# Screendumps and the serial log land in build/tiles-check. ISO=... boots
# another image. The rules alone are outside/iUserApps/tiles/test/game_test.cpp.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$ROOT/build/tiles-check"
QEMU_DIR="${QEMU_DIR:-/c/Program Files/qemu}"
ISO="${ISO:-$ROOT/build/iboot.iso}"
[ -f "$ISO" ] || { echo "missing $ISO" >&2; exit 2; }
mkdir -p "$OUT"
rm -f "$OUT"/tiles-*.ppm
cp "$ISO" "$OUT/iboot.iso"
cd "$OUT"
python.exe "$(cygpath -w "$ROOT/tools/tiles-check/check.py")" --qemu "$(cygpath -w "$QEMU_DIR/qemu-system-x86_64.exe")" \
  --firmware "$(cygpath -w "$QEMU_DIR/share")" --iso iboot.iso --out . --whpx
