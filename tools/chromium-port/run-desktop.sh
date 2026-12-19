#!/bin/bash
# The desktop with Chromium on its root disk (stage.sh): the real system image
# (cmake's build/initrd-entries.txt) with /bin/login swapped for
# desktop_driver.c, which starts the compositor and then content_shell on the
# InstantOS Ozone platform. Runs COMMAND with the VM up (OUT_DIR exported: QMP
# on $OUT_DIR/qmp.sock, serial.log beside it), then stops QEMU. As the Ladybird
# port's run-desktop.sh.
#
#   run-desktop.sh COMMAND...        e.g. python3 tools/chromium-port/desktop_check.py
#
#   PORT, OUT     as build.sh          OUT_DIR  ~/chromium-port/desktop
#   PROGRAM_ARGV  the program and its arguments, C strings separated by commas
#                 (desktop_driver.c has content_shell on /cr/hello.html)
#   DRIVER_CFLAGS for desktop_driver.c (-DEXTRA_ENV='"INSTANTOS_OZONE_LOG=1"')
#   STAGE         the script that fills the disk (stage.sh; tools/electron-port's)
#   SKIP_STAGE=1  reuse the last disk;  DISK_MB (2560);  QEMU_* as there
#   DISK_OPTS     more -drive options (throttling.iops-total=100: a hard disk's seeks)
#   DISK_CACHE    QEMU's cache mode for the throwaway disk (unsafe: a flush is no
#                 host fsync, which on hippo held QEMU's lock for seconds)
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../.." && pwd)"
: "${PORT:=$HOME/chromium-port}" "${OUT_DIR:=$PORT/desktop}" "${DISK_MB:=2560}"
export PATH="/usr/lib/llvm-20/bin:$PATH" OUT_DIR
B="$tree/build"
mkdir -p "$OUT_DIR"
if [ "${SKIP_STAGE:-0}" != 1 ]; then
  rm -rf "$OUT_DIR/root"
  bash "${STAGE:-$here/stage.sh}" "$OUT_DIR/root"
  rm -f "$OUT_DIR/root.img"; truncate -s "${DISK_MB}M" "$OUT_DIR/root.img"
  mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
    -E lazy_itable_init=0,lazy_journal_init=0 -d "$OUT_DIR/root" "$OUT_DIR/root.img"
fi
cp "$OUT_DIR/root.img" "$OUT_DIR/run.img"

clang --target=x86_64-unknown-elf -ffreestanding -fPIE -fno-stack-protector -nostdinc -O1 \
  ${PROGRAM_ARGV:+"-DPROGRAM_ARGV=$PROGRAM_ARGV"} ${DRIVER_CFLAGS:-} -c "$here/desktop_driver.c" -o "$OUT_DIR/driver.o"
ld.lld --gc-sections --build-id=none --hash-style=sysv -z max-page-size=0x1000 \
  -pie -e _start --dynamic-linker /lib/ld-instantos.so -o "$OUT_DIR/driver" "$OUT_DIR/driver.o"
ENTRIES=()
while IFS= read -r entry; do
  case "$entry" in
    ""|bin/login:*) ;;
    *) ENTRIES+=("$entry") ;;
  esac
done < "$B/initrd-entries.txt"
ENTRIES+=("bin/login:$OUT_DIR/driver")
ISO_ROOT="$OUT_DIR/iso"; EFI_DIR="$ISO_ROOT/EFI/BOOT"; EFI_IMG="$EFI_DIR/efiboot.img"
rm -rf "$ISO_ROOT"; mkdir -p "$EFI_DIR"
"$B/mkInitrd_build/mkInitrd" "$OUT_DIR/initrd.img" "${ENTRIES[@]}" >/dev/null
# sized to what it holds (the initrd outgrew a fixed 128 MiB: mcopy said "Disk full")
efi_mb=$(stat -c %s "$B/BOOTX64.EFI" "$B/INSTANTOS.EFI" "$OUT_DIR/initrd.img" | awk '{ s += $1 } END { print int(s / 1048576) + 16 }')
dd if=/dev/zero of="$EFI_IMG" bs=1M count="$efi_mb" status=none
mformat -i "$EFI_IMG" ::
mmd -i "$EFI_IMG" ::/EFI ::/EFI/BOOT
mcopy -i "$EFI_IMG" "$B/BOOTX64.EFI" "$B/INSTANTOS.EFI" ::/EFI/BOOT/
mcopy -i "$EFI_IMG" "$OUT_DIR/initrd.img" ::/EFI/BOOT/INITRD
xorriso -as mkisofs -R -J -joliet-long -iso-level 3 -eltorito-alt-boot -e EFI/BOOT/efiboot.img -no-emul-boot \
  -o "$OUT_DIR/desktop.iso" "$ISO_ROOT" >/dev/null 2>&1
rm -rf "$ISO_ROOT"

cp /usr/share/edk2/x64/OVMF_VARS.4m.fd "$OUT_DIR/OVMF_VARS.fd"
rm -f "$OUT_DIR/qmp.sock"; : > "$OUT_DIR/serial.log"
timeout "${QEMU_TIMEOUT:-900}" qemu-system-x86_64 \
  -drive "if=pflash,format=raw,readonly=on,file=/usr/share/edk2/x64/OVMF_CODE.4m.fd" \
  -drive "if=pflash,format=raw,file=$OUT_DIR/OVMF_VARS.fd" \
  -drive "file=$OUT_DIR/desktop.iso,media=cdrom" \
  -device ich9-ahci,id=ahci -drive "id=d0,file=$OUT_DIR/run.img,if=none,format=raw,cache=${DISK_CACHE:-unsafe}${DISK_OPTS:+,$DISK_OPTS}" -device ide-hd,drive=d0,bus=ahci.0 \
  -device qemu-xhci,id=usb -device usb-kbd,bus=usb.0 -device usb-mouse,bus=usb.0 \
  -device virtio-net-pci,netdev=net0,disable-legacy=on,disable-modern=off -netdev "${NETDEV:-user,id=net0}" \
  -accel "${QEMU_ACCEL:-kvm}" -cpu max,+tsc -m "${QEMU_MEM:-4G}" -smp "${QEMU_SMP:-4}" -display none -monitor none \
  -fw_cfg name=opt/instantos/autologin,string=root \
  -qmp "unix:$OUT_DIR/qmp.sock,server,nowait" -serial "file:$OUT_DIR/serial.log" -no-reboot ${QEMU_EXTRA_ARGS:-} &
qemu=$!
trap 'kill $qemu 2>/dev/null || true' EXIT
"$@"
