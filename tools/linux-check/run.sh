#!/usr/bin/env bash
# Linux programs in the OS (Git Bash on Windows, QEMU with WHPX): an ext4 root
# with an Ubuntu 24.04 tree at /Linux (debootstrap'd in WSL's
# /root/zlinux/rootfs: debootstrap --variant=minbase
# --include=python3-minimal,file,less noble), the autorun.sh beside this
# script; boots build/iboot.iso and reads /linux.log off the disk.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$ROOT/build/linux-check"
QEMU_DIR="${QEMU_DIR:-/c/Program Files/qemu}"
mkdir -p "$OUT"
if [ "${SKIP_DISK:-0}" != 1 ]; then
MSYS_NO_PATHCONV=1 wsl -u root -e bash -c '
set -e
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
cd /mnt/d/projects/InstantOS
w=/root/zlinux/stage; rm -rf $w; mkdir -p $w/tmp $w/root
cp -a /root/zlinux/rootfs $w/Linux
rm -rf $w/Linux/dev/* $w/Linux/var/cache/apt/archives/*.deb
tr -d "\r" < tools/linux-check/autorun.sh > $w/autorun.sh
chmod 755 $w/autorun.sh
rm -f /root/zlinux/disk.img; truncate -s 1G /root/zlinux/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w /root/zlinux/disk.img
cp --sparse=always /root/zlinux/disk.img build/linux-check/disk.img
' || exit 1
fi
cp "$QEMU_DIR/share/edk2-i386-vars.fd" "$OUT/vars.fd"
rm -f "$OUT/serial.log"
"$QEMU_DIR/qemu-system-x86_64.exe" \
  -drive if=pflash,format=raw,readonly=on,file="$QEMU_DIR/share/edk2-x86_64-code.fd" \
  -drive if=pflash,format=raw,file="$OUT/vars.fd" \
  -drive file="$ROOT/build/iboot.iso",media=cdrom \
  -display none -vga none -device virtio-vga \
  -accel whpx,kernel-irqchip=off -cpu max,vmx=off,svm=off,lmce=off,sgx=off,sgx1=off,sgxlc=off \
  -drive id=d,file="$OUT/disk.img",if=none,format=raw -device ich9-ahci,id=ahci -device ide-hd,drive=d,bus=ahci.0 \
  -device qemu-xhci,id=usb -device usb-kbd,bus=usb.0 -device usb-mouse,bus=usb.0 \
  -fw_cfg name=opt/instantos/autologin,string=root \
  -chardev file,id=s,path="$OUT/serial.log" -serial chardev:s -monitor none \
  -m 3G -smp 2 -no-reboot &
QPID=$!
for i in $(seq 1 240); do
  sleep 1
  grep -q "autorun: running" "$OUT/serial.log" 2>/dev/null && break
done
sleep "${WAIT_S:-120}"
kill $QPID 2>/dev/null; wait $QPID 2>/dev/null
grep -E "User process crash|Unknown Instruction" "$OUT/serial.log"
MSYS_NO_PATHCONV=1 wsl -e bash -c 'debugfs -R "cat /linux.log" /mnt/d/projects/InstantOS/build/linux-check/disk.img 2>/dev/null' | tee "$OUT/linux.log"
grep -q "^END" "$OUT/linux.log"
