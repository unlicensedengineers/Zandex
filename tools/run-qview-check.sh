#!/usr/bin/env bash
# qView (tools/build-qview.sh) on Zandex, on hippo with KVM: the desktop image
# (ISO=) and a disk with Qt in /usr, the item in /Apps/qView and a test
# picture; /autorun.sh opens the picture and tools/qview-port/check.py looks
# for it on screen. Passes only with "[qview-check] SCORE ... fail=0".
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
QT_PORT="${QT_PORT:-$HOME/qt-port}"
OUT="${OUT_DIR:-$HOME/qview-check}"
ISO="${ISO:-$ROOT/build/iboot.iso}"
ITEM="${ITEM:-$ROOT/build/qview/item}"
MLIBC_ROOT="${MLIBC_ROOT:-$ROOT/build/mlibc-root}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
[ -f "$ISO" ] || { echo "missing $ISO" >&2; exit 2; }
[ -d "$ITEM/files/qView" ] || { echo "no qView item (tools/build-qview.sh)" >&2; exit 2; }
mkdir -p "$OUT"

w=$(mktemp -d "$HOME/qview-check.XXXXXX"); trap 'rm -rf "$w"' EXIT
s="$w/stage"
mkdir -p "$s/usr/lib" "$s/tmp" "$s/root/Pictures" "$s/root/.config/qView" "$s/Apps"
# Past its first-start welcome dialog.
printf '[General]\nfirstlaunch=true\n' > "$s/root/.config/qView/qView.conf"
cp -a "$QT_PORT/stage/usr/lib/." "$s/usr/lib/"
rm -rf "$s/usr/lib/cmake" "$s/usr/lib/pkgconfig" "$s/usr/lib/qt6/mkspecs" "$s/usr/lib/qt6/modules" "$s"/usr/lib/*.prl
find "$s/usr/lib" -name "*.so*" -type f -exec llvm-strip --strip-unneeded {} +
for f in libc++.so.1 libc++abi.so.1 libunwind.so.1; do llvm-strip -o "$s/usr/lib/$f" "$MLIBC_ROOT/lib/$f"; done
cp -a "$ITEM/files/qView" "$s/Apps/qView"
# The picture: 320x200 of one colour (#d0307a), a 40 px white square in it.
python3 - "$s/root/Pictures/test.png" <<'PY'
import struct, sys, zlib
w, h = 320, 200
rows = b""
for y in range(h):
    row = bytearray()
    for x in range(w):
        row += b"\xff\xff\xff" if 140 <= x < 180 and 80 <= y < 120 else b"\xd0\x30\x7a"
    rows += b"\x00" + bytes(row)
def chunk(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")
open(sys.argv[1], "wb").write(png)
PY
cat > "$s/autorun.sh" <<'AUTORUN'
exec > /autorun.log 2>&1
export LD_LIBRARY_PATH=/usr/lib HOME=/root PATH=/usr/bin:/bin
/Apps/qView/stuff/bin/qview /root/Pictures/test.png 2>&1 | sed -u 's/^/QVIEW /' > /dev/console &
sleep 60
echo "QVIEW minute" > /dev/console
AUTORUN
truncate -s 2G "$w/disk.img"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d "$s" "$w/disk.img"
mv "$w/disk.img" "$OUT/qview-check.img"
timeout "${CHECK_TIMEOUT:-1200}" python3 "$ROOT/tools/qview-port/check.py" --iso "$ISO" --disk "$OUT/qview-check.img" --out "$OUT"
