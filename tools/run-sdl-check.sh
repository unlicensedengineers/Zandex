#!/usr/bin/env bash
# SDL2 on Zandex in QEMU (Linux with KVM: hippo): a disk with the sdl2 item in
# /usr and tools/sdl-port/sdl_check.c as /sdltest/sdl-check, started by
# /autorun.sh once the desktop is up; tools/sdl-port/check.py works it over
# QMP. Passes only with "[sdl-check] SCORE ... fail=0". Needs
# tools/build-sdl2.sh first. ISO= picks the image (default build/iboot.iso).
# SDL_GL=1 runs tools/sdl-port/sdl_gl_check.c instead (OpenGL ES 2, desktop
# OpenGL and the opengles2 renderer through Mesa's EGL; the image needs Mesa)
# with tools/sdl-port/gl_check.py: "[sdl-gl-check] SCORE ... fail=0".
# SDL_VK=1: sdl-vk-check with tools/sdl-port/vk_check.py (Vulkan windows).
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PROG=sdl-check CHECK="$ROOT/tools/sdl-port/check.py"
[ "${SDL_GL:-0}" = 1 ] && { PROG=sdl-gl-check; CHECK="$ROOT/tools/sdl-port/gl_check.py"; }
[ "${SDL_VK:-0}" = 1 ] && { PROG=sdl-vk-check; CHECK="$ROOT/tools/sdl-port/vk_check.py"; }
OUT="${OUT_DIR:-$ROOT/build/$PROG}"
ISO="${ISO:-$ROOT/build/iboot.iso}"
[ -f "$ISO" ] || { echo "missing $ISO" >&2; exit 2; }
[ -x "$ROOT/build/sdl2/$PROG" ] || { echo "build/sdl2 missing: run tools/build-sdl2.sh" >&2; exit 2; }
mkdir -p "$OUT"

w=$(mktemp -d "$HOME/sdl-check.XXXXXX"); trap 'rm -rf "$w"' EXIT
mkdir -p "$w/stage/usr" "$w/stage/sdltest" "$w/stage/tmp" "$w/stage/root"
cp -a "$ROOT/build/sdl2/item/files/." "$w/stage/usr/"
cp "$ROOT/build/sdl2/$PROG" "$w/stage/sdltest/"
cat > "$w/stage/autorun.sh" <<EOF
exec > /autorun.log 2>&1
export LD_LIBRARY_PATH=/usr/lib HOME=/root
if [ $PROG = sdl-vk-check ]; then
  /sdltest/$PROG > /dev/console 2>&1; echo "SDLVKEXIT \$?" > /dev/console
else
  /sdltest/$PROG
fi
EOF
truncate -s 512M "$w/disk.img"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d "$w/stage" "$w/disk.img"
cp "$w/disk.img" "$OUT/$PROG.img"
timeout "${CHECK_TIMEOUT:-600}" python3 "$CHECK" --iso "$ISO" --disk "$OUT/$PROG.img" --out "$OUT"
