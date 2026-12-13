#!/usr/bin/env bash
# Qt Widgets on Zandex (plans/prism.md step 1), on hippo with KVM: the desktop
# image (ISO=, default build/iboot.iso) and a disk with Qt in /usr (the stage
# of tools/build-qt.sh) and /usr/bin/qt-check. tools/qt-port/check.py drives
# the window over QMP. Passes only with "[qt-check] SCORE ... fail=0".
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
QT_PORT="${QT_PORT:-$HOME/qt-port}"
OUT="${OUT_DIR:-$HOME/qt-check}"
ISO="${ISO:-$ROOT/build/iboot.iso}"
MLIBC_ROOT="${MLIBC_ROOT:-$ROOT/build/mlibc-root}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
[ -f "$ISO" ] || { echo "missing $ISO" >&2; exit 2; }
[ -x "$QT_PORT/qt-check" ] || { echo "no qt-check (ONLY=qt-check tools/build-qt.sh)" >&2; exit 2; }
mkdir -p "$OUT"

w=$(mktemp -d "$HOME/qt-check.XXXXXX"); trap 'rm -rf "$w"' EXIT
s="$w/stage"
mkdir -p "$s/usr/bin" "$s/usr/lib" "$s/tmp" "$s/root"
cp -a "$QT_PORT/stage/usr/lib/." "$s/usr/lib/"
rm -rf "$s/usr/lib/cmake" "$s/usr/lib/pkgconfig" "$s/usr/lib/qt6/mkspecs" "$s/usr/lib/qt6/modules" "$s"/usr/lib/*.prl
find "$s/usr/lib" -name "*.so*" -type f -exec llvm-strip --strip-unneeded {} +
for f in libc++.so.1 libc++abi.so.1 libunwind.so.1; do llvm-strip -o "$s/usr/lib/$f" "$MLIBC_ROOT/lib/$f"; done
llvm-strip -o "$s/usr/bin/qt-check" "$QT_PORT/qt-check"
cat > "$s/autorun.sh" <<'EOF'
exec > /autorun.log 2>&1
export LD_LIBRARY_PATH=/usr/lib HOME=/root PATH=/usr/bin:/bin ${QT_ENV:-}
qt-check ${QT_ARGS:---fetch https://example.com/} 2>&1 | tee /qt.log | sed -u 's/^/QTCHECK /' > /dev/console
echo "QTCHECK clip: $(clip -o)" > /dev/console
EOF
sed -i "s|\${QT_ENV:-}|${QT_ENV:-}|" "$s/autorun.sh"
# QT_ARGS="--gl ...": qt-check's arguments instead of the fetch (the guest has no QT_ARGS).
[ -z "${QT_ARGS:-}" ] || sed -i "s|\${QT_ARGS:---fetch https://example.com/}|$QT_ARGS|" "$s/autorun.sh"
truncate -s 2G "$w/disk.img"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d "$s" "$w/disk.img"
mv "$w/disk.img" "$OUT/qt-check.img"
timeout "${CHECK_TIMEOUT:-1800}" python3 "$ROOT/tools/qt-port/check.py" --iso "$ISO" --disk "$OUT/qt-check.img" --out "$OUT"
