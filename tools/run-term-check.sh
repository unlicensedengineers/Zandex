#!/usr/bin/env bash
# The terminal essentials inside Zandex (Linux with KVM, e.g. hippo): boots an
# image with bash (ISO, default build/iboot-desktop.iso) and an ext4 root
# holding the Store items of tools/build-term-tools.sh under /usr, ptyrun and
# the key scripts of tools/term-port in /termtest, and its autorun.sh as
# /autorun.sh. FROM_STORE=1 leaves the items off the disk, so the guest gets
# them from the real Store first. Passes only with "TERMCHECK SCORE ... fail=0".
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${OUT_DIR:-$ROOT/build/term-check}"
ISO="${ISO:-$ROOT/build/iboot-desktop.iso}"
S="${MLIBC_ROOT:-$ROOT/build/mlibc-root}"
ITEMS="nano less vim tmux jq sqlite"
mkdir -p "$OUT"
[ -f "$ISO" ] || { echo "missing $ISO" >&2; exit 2; }
if [ -z "${FROM_STORE:-}" ]; then
  for i in $ITEMS; do [ -d "$ROOT/build/$i/item/files" ] || { echo "build/$i/item missing: run tools/build-term-tools.sh" >&2; exit 2; }; done
fi
export PATH=/usr/lib/llvm-20/bin:$PATH

w=$(mktemp -d "$HOME/term-check.XXXXXX"); trap 'rm -rf "$w"' EXIT
mkdir -p "$w/stage/tmp" "$w/stage/root" "$w/stage/usr" "$w/stage/Apps" "$w/stage/termtest"
if [ -z "${FROM_STORE:-}" ]; then
  for i in $ITEMS; do cp -a "$ROOT/build/$i/item/files/." "$w/stage/usr/"; done
fi
CF="--target=x86_64-unknown-elf -ffreestanding -fPIE -fno-stack-protector -O1 -nostdlibinc -isystem $S/include -D_GNU_SOURCE"
LF="--target=x86_64-unknown-elf -pie -nostdlib -fuse-ld=lld -L$S/lib -Wl,--dynamic-linker,/lib/mlibc/ld-instantos.so -Wl,-rpath,/lib/mlibc $S/lib/crt1.o"
clang $CF $LF "$ROOT/tools/ncurses-port/ptyrun.c" -lc -o "$w/stage/termtest/ptyrun" || exit 1
cp "$ROOT"/tools/term-port/*.keys "$w/stage/termtest/"
cp "$ROOT/tools/term-port/autorun.sh" "$w/stage/autorun.sh"
truncate -s 1G "$w/disk.img"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d "$w/stage" "$w/disk.img"
cp "$w/disk.img" "$OUT/term-check.img"

OVMF_CODE="${OVMF_CODE:-/usr/share/edk2/x64/OVMF_CODE.4m.fd}"
cp "${OVMF_VARS_SRC:-/usr/share/edk2/x64/OVMF_VARS.4m.fd}" "$OUT/vars.fd"
if [ -w /dev/kvm ] && [ "${QEMU_ACCEL:-}" != tcg ]; then ACCEL=(-accel kvm -cpu host); else ACCEL=(-accel tcg,thread=multi -cpu max); fi
rm -f "$OUT/serial.log"
timeout "${CHECK_TIMEOUT:-600}" qemu-system-x86_64 \
  -drive if=pflash,format=raw,readonly=on,file="$OVMF_CODE" -drive if=pflash,format=raw,file="$OUT/vars.fd" \
  -drive file="$ISO",media=cdrom -display none -vga std "${ACCEL[@]}" \
  -device ich9-ahci,id=ahci -drive id=d0,file="$OUT/term-check.img",if=none,format=raw -device ide-hd,drive=d0,bus=ahci.0 \
  -device virtio-net-pci,disable-legacy=on,disable-modern=off,netdev=net0 -netdev user,id=net0 \
  -fw_cfg name=opt/instantos/autologin,string=root \
  -chardev file,id=serial0,path="$OUT/serial.log" -serial chardev:serial0 -monitor none \
  -m "${QEMU_MEM:-3G}" -smp "${QEMU_SMP:-2}" -no-reboot &
QPID=$!
for _ in $(seq 1 "${CHECK_TIMEOUT:-600}"); do
  grep -aq TERMCHECK_DONE "$OUT/serial.log" 2>/dev/null && { sleep 2; break; }
  kill -0 $QPID 2>/dev/null || break
  sleep 1
done
kill $QPID 2>/dev/null; wait $QPID 2>/dev/null
grep -a "TERMCHECK\|TERMOUT" "$OUT/serial.log"
grep -a -c "User process crash" "$OUT/serial.log" | sed 's/^/user process crashes: /'
grep -aq "TERMCHECK SCORE .* fail=0" "$OUT/serial.log"
