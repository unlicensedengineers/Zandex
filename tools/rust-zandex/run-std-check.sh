#!/usr/bin/env bash
# Rust's std for x86_64-unknown-zandex in the OS (plans/native-toolchain.md
# step 4; Git Bash on Windows, QEMU with WHPX): build/zandex-rust/std-check
# (tools/build-rust-zandex.sh on hippo, copied here) on an ext4 root as
# /Users/t/std-check with an /autorun.sh that runs it, the log read off the disk.
# Needs build/iboot.iso with the native C library and libunwind in
# /System/Libraries. Passes only with "[zrust] SCORE ... fail=0".
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$ROOT/build/zandex-rust-check"
QEMU_DIR="${QEMU_DIR:-/c/Program Files/qemu}"
mkdir -p "$OUT"
MSYS_NO_PATHCONV=1 wsl -e bash -c '
set -e
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
cd /mnt/d/projects/InstantOS
w=$(mktemp -d ~/zandex-rust-check.XXXXXX); trap "rm -rf $w" EXIT
mkdir -p $w/stage/Users/t/tmp $w/stage/tmp $w/stage/root
cp build/zandex-rust/std-check $w/stage/Users/t/std-check
printf "#!/bin/bash\ncd /Users/t && TMPDIR=/Users/t/tmp /Users/t/std-check > /Users/t/zrust.log 2>&1\necho rc=\$? >> /Users/t/zrust.log\nsync\n" > $w/stage/autorun.sh
chmod 755 $w/stage/Users/t/std-check $w/stage/autorun.sh
truncate -s 128M $w/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w/stage $w/disk.img
cp --sparse=always $w/disk.img build/zandex-rust-check/disk.img
' || exit 1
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
sleep 60
kill $QPID 2>/dev/null; wait $QPID 2>/dev/null
grep -E "User process crash|Unknown Instruction|\[abi\]|\[signal\]" "$OUT/serial.log"
MSYS_NO_PATHCONV=1 wsl -e bash -c 'debugfs -R "cat /Users/t/zrust.log" /mnt/d/projects/InstantOS/build/zandex-rust-check/disk.img 2>/dev/null' | tee "$OUT/zrust.log"
grep -q "\[zrust\] SCORE pass=[0-9]* fail=0" "$OUT/zrust.log"
