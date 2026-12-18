#!/bin/bash
# The desktop with Ladybird on its root disk: the real system image (cmake's
# build/initrd-entries.txt) with /bin/login swapped for desktop_driver.c, which
# starts the browser on URL. Runs COMMAND with the VM up (OUT_DIR exported: QMP
# on $OUT_DIR/qmp.sock, serial.log beside it), then stops QEMU.
#
#   URL=https://example.com/ run-desktop.sh COMMAND...
#
#   PORT        the work directory; ~/ladybird
#   SKIP_STAGE  1: the disk made by the last run
#   DRIVER_CFLAGS  for desktop_driver.c (-DSOUND=1: run-sound-suite.sh)
#   QEMU_EXTRA_ARGS  more QEMU arguments (an audio device and its capture)
#   LADYBIRD_CFG  written to the disk's /ladybird.cfg (gpu: paint through Vulkan
#               when there is a GPU; QEMU has none, so that checks the fallback)
#   DISK_OPTS   more options for the root disk's -drive, e.g. a hard disk's
#               speed: throttling.iops-total=80 (about 12 ms a command, as the PC's)
#   NETDEV      the NIC's backend; user,id=net0 (slirp). A tap such as
#               tools/net-suite/pppoe/pppoe.sh's puts the guest's own TCP on the
#               internet: tap,id=net0,ifname=ios-tap,script=no,downscript=no
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../.." && pwd)"
: "${PORT:=$HOME/ladybird}" "${OUT_DIR:=$PORT/desktop}" "${URL:=about:newtab}" "${DISK_MB:=1536}"
export PATH="/opt/tools/bin:/usr/lib/llvm-20/bin:$PATH" OUT_DIR
B="$tree/build"
mkdir -p "$OUT_DIR"
if [ "${SKIP_STAGE:-0}" != 1 ]; then
  bash "$here/package.sh" "$OUT_DIR/root"
  mkdir -p "$OUT_DIR/root"/{usr,etc,tmp,bin,lib,dev,proc,sys,root}
  echo "InstantOS ext4 in-OS test seed" > "$OUT_DIR/root/readme.txt"
  rm -f "$OUT_DIR/root/ladybird.cfg"
  [ -z "${LADYBIRD_CFG:-}" ] || echo "$LADYBIRD_CFG" > "$OUT_DIR/root/ladybird.cfg"
  rm -f "$OUT_DIR/root.img"; truncate -s "${DISK_MB}M" "$OUT_DIR/root.img"
  mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
    -E lazy_itable_init=0,lazy_journal_init=0 -d "$OUT_DIR/root" "$OUT_DIR/root.img"
fi
cp "$OUT_DIR/root.img" "$OUT_DIR/run.img"

clang --target=x86_64-unknown-elf -ffreestanding -fPIE -fno-stack-protector -nostdinc -O1 -DURL="\"$URL\"" ${DRIVER_CFLAGS:-} \
  -c "$here/desktop_driver.c" -o "$OUT_DIR/driver.o"
ld.lld --gc-sections --build-id=none --hash-style=sysv -z max-page-size=0x1000 \
  -pie -e _start --dynamic-linker /lib/ld-instantos.so -o "$OUT_DIR/driver" "$OUT_DIR/driver.o"
ENTRIES=()
while IFS= read -r entry; do
  case "$entry" in
    ""|bin/login:*|ssl/certs/ca-certificates.crt:*) ;;
    *) ENTRIES+=("$entry") ;;
  esac
done < "$B/initrd-entries.txt"
ENTRIES+=("bin/login:$OUT_DIR/driver" "ssl/certs/ca-certificates.crt:${CACERT:-$B/cacert/cacert.pem}")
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
timeout "${QEMU_TIMEOUT:-600}" qemu-system-x86_64 \
  -drive "if=pflash,format=raw,readonly=on,file=/usr/share/edk2/x64/OVMF_CODE.4m.fd" \
  -drive "if=pflash,format=raw,file=$OUT_DIR/OVMF_VARS.fd" \
  -drive "file=$OUT_DIR/desktop.iso,media=cdrom" \
  -device ich9-ahci,id=ahci -drive "id=d0,file=$OUT_DIR/run.img,if=none,format=raw${DISK_OPTS:+,$DISK_OPTS}" -device ide-hd,drive=d0,bus=ahci.0 \
  -device qemu-xhci,id=usb -device usb-kbd,bus=usb.0 -device usb-mouse,bus=usb.0 \
  -device virtio-net-pci,netdev=net0,disable-legacy=on,disable-modern=off -netdev "${NETDEV:-user,id=net0}" \
  -accel "${QEMU_ACCEL:-kvm}" -cpu max,+tsc -m "${QEMU_MEM:-4G}" -smp "${QEMU_SMP:-4}" -display none -monitor none \
  -fw_cfg name=opt/instantos/autologin,string=root \
  -qmp "unix:$OUT_DIR/qmp.sock,server,nowait" -serial "file:$OUT_DIR/serial.log" -no-reboot ${QEMU_EXTRA_ARGS:-} &
qemu=$!
trap 'kill $qemu 2>/dev/null || true' EXIT
# For a COMMAND that waits for the guest to end QEMU itself (run-sound-suite.sh).
export QEMU_PID=$qemu
"$@"
