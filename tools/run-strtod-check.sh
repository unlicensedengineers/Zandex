#!/usr/bin/env bash
# mlibc's strtod family, wcstod, sscanf's floats and printf's read-back inside
# Zandex (Linux with KVM, e.g. hippo; TCG elsewhere): builds
# tools/strtod-check/strtod_check.c with the Ladybird port's instantos-cc
# against build/mlibc-root, boots build/iboot.iso (rebuilt with the same mlibc:
# programs load /lib/mlibc/libc.so from it) with the program on an ext4 root
# and tools/strtod-check/autorun.sh as /autorun.sh.
# Passes only with "STRTOD SCORE ... fail=0".
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${OUT_DIR:-$ROOT/build/strtod-check}"
ISO="${ISO:-$ROOT/build/iboot.iso}"
mkdir -p "$OUT"
[ -f "$ISO" ] || { echo "missing $ISO" >&2; exit 2; }

"$ROOT/tools/ladybird-port/instantos-cc" -O2 -o "$OUT/strtod-check" "$ROOT/tools/strtod-check/strtod_check.c" -lm || exit 1

w=$(mktemp -d "$HOME/strtod-check.XXXXXX"); trap 'rm -rf "$w"' EXIT
mkdir -p "$w/stage/tmp" "$w/stage/root" "$w/stage/Apps"
cp "$OUT/strtod-check" "$w/stage/strtod-check"; chmod 755 "$w/stage/strtod-check"
cp "$ROOT/tools/strtod-check/autorun.sh" "$w/stage/autorun.sh"
truncate -s 256M "$w/disk.img"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d "$w/stage" "$w/disk.img"
cp "$w/disk.img" "$OUT/strtod-check.img"

OVMF_CODE="${OVMF_CODE:-/usr/share/edk2/x64/OVMF_CODE.4m.fd}"
cp "${OVMF_VARS_SRC:-/usr/share/edk2/x64/OVMF_VARS.4m.fd}" "$OUT/vars.fd"
if [ -w /dev/kvm ] && [ "${QEMU_ACCEL:-}" != tcg ]; then ACCEL=(-accel kvm -cpu host); else ACCEL=(-accel tcg,thread=multi -cpu max); fi
rm -f "$OUT/serial.log"
timeout "${CHECK_TIMEOUT:-600}" qemu-system-x86_64 \
  -drive if=pflash,format=raw,readonly=on,file="$OVMF_CODE" -drive if=pflash,format=raw,file="$OUT/vars.fd" \
  -drive file="$ISO",media=cdrom -display none -vga std "${ACCEL[@]}" \
  -device ich9-ahci,id=ahci -drive id=d0,file="$OUT/strtod-check.img",if=none,format=raw -device ide-hd,drive=d0,bus=ahci.0 \
  -fw_cfg name=opt/instantos/autologin,string=root \
  -chardev file,id=serial0,path="$OUT/serial.log" -serial chardev:serial0 -monitor none \
  -m "${QEMU_MEM:-2G}" -smp "${QEMU_SMP:-2}" -no-reboot &
QPID=$!
for _ in $(seq 1 "${CHECK_TIMEOUT:-600}"); do
  grep -aq STRTOD_DONE "$OUT/serial.log" 2>/dev/null && { sleep 2; break; }
  kill -0 $QPID 2>/dev/null || break
  sleep 1
done
kill $QPID 2>/dev/null; wait $QPID 2>/dev/null
grep -a "STRTOD " "$OUT/serial.log"
grep -aq "STRTOD SCORE .* fail=0" "$OUT/serial.log"
