#!/usr/bin/env bash
# An SDL2 game (or mpv: GAME=mpv) in QEMU (Linux with KVM: hippo): GAME=freedoom (default). A disk
# with the SDL items in /usr and the game's bundle in /Apps, its /autorun.sh
# starting the game once the desktop is up; tools/games-port/GAME_check.py
# plays it over QMP. Passes only with "SCORE ... fail=0". Needs
# tools/build-sdl2.sh and tools/build-sdl-games.sh first. ISO= picks the image.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
GAME="${GAME:-freedoom}"
OUT="${OUT_DIR:-$ROOT/build/game-check-$GAME}"
ISO="${ISO:-$ROOT/build/iboot.iso}"
[ -f "$ISO" ] || { echo "missing $ISO" >&2; exit 2; }
case "$GAME" in
  freedoom) ITEMS="sdl2 sdl2-mixer sdl2-net"; RUN='/Apps/Freedoom/stuff/bin/freedoom' ;;
  opentyrian) ITEMS="sdl2 sdl2-net"; RUN='/Apps/OpenTyrian/stuff/bin/opentyrian' ;;
  mgba) ITEMS="sdl2"; RUN='/Apps/mGBA/stuff/bin/mgba /testrom.gba'
        EXTRA="$ROOT/build/mgba/testrom.gba" ;;
  scummvm) ITEMS="sdl2 libcxx"; RUN='/Apps/ScummVM/stuff/bin/scummvm sky' ;;
  mpv) ITEMS="sdl2"; RUN='/Apps/mpv/stuff/bin/mpv --loop=inf /clip.webm > /dev/console 2>&1; echo "MPVEXIT rc=$?" > /dev/console'
       EXTRA="$ROOT/build/mpv/clip.webm"; CHECK="$ROOT/tools/mpv-port/check.py" ;;
  *) echo "unknown GAME $GAME" >&2; exit 2 ;;
esac
for i in $ITEMS $GAME; do
  [ -d "$ROOT/build/$i/item/files" ] || { [ -d "/root/store-items/$i/files" ] && mkdir -p "$ROOT/build/$i" && ln -sfn "/root/store-items/$i" "$ROOT/build/$i/item"; }; [ -d "$ROOT/build/$i/item/files" ] || { echo "build/$i/item missing" >&2; exit 2; }
done
mkdir -p "$OUT"

w=$(mktemp -d "$HOME/game-check.XXXXXX"); trap 'rm -rf "$w"' EXIT
mkdir -p "$w/stage/usr" "$w/stage/Apps" "$w/stage/tmp" "$w/stage/root"
for i in $ITEMS; do cp -a "$ROOT/build/$i/item/files/." "$w/stage/usr/"; done
cp -a "$ROOT/build/$GAME/item/files/." "$w/stage/Apps/"
[ -z "${EXTRA:-}" ] || cp "$EXTRA" "$w/stage/"
cat > "$w/stage/autorun.sh" <<EOF
exec > /autorun.log 2>&1
export HOME=/root LD_LIBRARY_PATH=/usr/lib
$RUN > /dev/console 2>&1
EOF
truncate -s 1G "$w/disk.img"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d "$w/stage" "$w/disk.img"
cp "$w/disk.img" "$OUT/disk.img"
timeout "${CHECK_TIMEOUT:-600}" python3 "${CHECK:-$ROOT/tools/games-port/${GAME}_check.py}" --iso "$ISO" --disk "$OUT/disk.img" --out "$OUT"
