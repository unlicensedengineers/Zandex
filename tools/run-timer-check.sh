#!/usr/bin/env bash
# POSIX timers inside Zandex (Linux with KVM, e.g. hippo; TCG elsewhere):
# builds tools/timer-check/timer_check.c with the Ladybird port's instantos-cc
# against build/mlibc-root and boots build/iboot.iso (with the same kernel and
# mlibc) with it on an ext4 root and tools/timer-check/autorun.sh as
# /autorun.sh, which also runs coreutils' timeout. Passes only with
# "TIMER SCORE ... fail=0" and both timeout lines ok.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${OUT_DIR:-$ROOT/build/timer-check}"
ISO="${ISO:-$ROOT/build/iboot.iso}"
mkdir -p "$OUT"
[ -f "$ISO" ] || { echo "missing $ISO" >&2; exit 2; }

"$ROOT/tools/ladybird-port/instantos-cc" -O2 -o "$OUT/timer-check" "$ROOT/tools/timer-check/timer_check.c" -lpthread || exit 1

w=$(mktemp -d "$HOME/timer-check.XXXXXX"); trap 'rm -rf "$w"' EXIT
mkdir -p "$w/stage/tmp" "$w/stage/root" "$w/stage/Apps"
cp "$OUT/timer-check" "$w/stage/timer-check"; chmod 755 "$w/stage/timer-check"
cp "$ROOT/tools/timer-check/autorun.sh" "$w/stage/autorun.sh"
truncate -s 256M "$w/disk.img"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d "$w/stage" "$w/disk.img"
cp "$w/disk.img" "$OUT/timer-check.img"

OVMF_CODE="${OVMF_CODE:-/usr/share/edk2/x64/OVMF_CODE.4m.fd}"
cp "${OVMF_VARS_SRC:-/usr/share/edk2/x64/OVMF_VARS.4m.fd}" "$OUT/vars.fd"
if [ -w /dev/kvm ] && [ "${QEMU_ACCEL:-}" != tcg ]; then ACCEL=(-accel kvm -cpu host); else ACCEL=(-accel tcg,thread=multi -cpu max); fi
rm -f "$OUT/serial.log"
timeout "${CHECK_TIMEOUT:-600}" qemu-system-x86_64 \
  -drive if=pflash,format=raw,readonly=on,file="$OVMF_CODE" -drive if=pflash,format=raw,file="$OUT/vars.fd" \
  -drive file="$ISO",media=cdrom -display none -vga std "${ACCEL[@]}" \
  -device ich9-ahci,id=ahci -drive id=d0,file="$OUT/timer-check.img",if=none,format=raw -device ide-hd,drive=d0,bus=ahci.0 \
  -fw_cfg name=opt/instantos/autologin,string=root \
  -chardev file,id=serial0,path="$OUT/serial.log" -serial chardev:serial0 -monitor none \
  -m "${QEMU_MEM:-2G}" -smp "${QEMU_SMP:-2}" -no-reboot &
QPID=$!
for _ in $(seq 1 "${CHECK_TIMEOUT:-600}"); do
  grep -aq TIMER_DONE "$OUT/serial.log" 2>/dev/null && { sleep 2; break; }
  kill -0 $QPID 2>/dev/null || break
  sleep 1
done
kill $QPID 2>/dev/null; wait $QPID 2>/dev/null
grep -a "TIMER " "$OUT/serial.log" | grep -av "TIMER_BEGIN"
grep -aq "TIMER SCORE .* fail=0" "$OUT/serial.log" && ! grep -aq "TIMER FAIL" "$OUT/serial.log"
