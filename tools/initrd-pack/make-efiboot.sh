#!/usr/bin/env bash
# The ISO's El Torito boot image: a FAT image just big enough for iboot, the
# kernel and the (packed) INITRD, which iboot reads from it as EFI\BOOT\*.
#
#   make-efiboot.sh IMG BOOTX64.EFI INSTANTOS.EFI INITRD
set -euo pipefail
img=$1 iboot=$2 kernel=$3 initrd=$4

bytes=$(( $(stat -c %s "$iboot") + $(stat -c %s "$kernel") + $(stat -c %s "$initrd") ))
# FAT's tables and the directory need a little room; 8 MiB plus 2% covers them.
mib=$(( bytes / 1048576 + bytes / 1048576 / 50 + 8 ))

mkdir -p "$(dirname "$img")"
rm -f "$img"
dd if=/dev/zero of="$img" bs=1M count="$mib" status=none
mformat -i "$img" ::
mmd -i "$img" ::/EFI ::/EFI/BOOT
mcopy -i "$img" "$iboot" ::/EFI/BOOT/BOOTX64.EFI
mcopy -i "$img" "$kernel" ::/EFI/BOOT/INSTANTOS.EFI
mcopy -i "$img" "$initrd" ::/EFI/BOOT/INITRD
echo "efiboot.img: ${mib} MiB"
