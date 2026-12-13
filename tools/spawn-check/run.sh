#!/usr/bin/env bash
# posix_spawn in the OS (Git Bash on Windows, QEMU with WHPX): builds
# spawn_test.c against the mlibc sysroot (WSL), puts it on an ext4 root with an
# /autorun.sh that runs it, boots build/iboot.iso, and reads its log off the
# disk (debugfs). Passes only with "[spawn] SCORE ... fail=0".
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$ROOT/build/spawn-check"
QEMU_DIR="${QEMU_DIR:-/c/Program Files/qemu}"
mkdir -p "$OUT"
MSYS_NO_PATHCONV=1 wsl -e bash -c '
set -e
export PATH=/usr/lib/llvm-20/bin:/usr/sbin:/usr/bin:/sbin:/bin
cd /mnt/d/projects/InstantOS
w=$(mktemp -d ~/spawn-check.XXXXXX); trap "rm -rf $w" EXIT
mkdir -p $w/stage/t $w/stage/tmp $w/stage/root
S=build/mlibc-root
clang --target=x86_64-unknown-elf -ffreestanding -fPIE -fno-stack-protector -O1 -Wall -nostdlibinc -isystem $S/include -D_GNU_SOURCE \
  --target=x86_64-unknown-elf -pie -nostdlib -fuse-ld=lld -L$S/lib -Wl,--dynamic-linker,/lib/mlibc/ld-instantos.so -Wl,-rpath,/lib/mlibc $S/lib/crt1.o \
  tools/spawn-check/spawn_test.c -lc -o $w/stage/t/spawn-test
printf "#!/bin/bash\n/t/spawn-test > /spawn.log 2>&1\nsync\n" > $w/stage/autorun.sh
chmod 755 $w/stage/t/spawn-test $w/stage/autorun.sh
truncate -s 128M $w/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w/stage $w/disk.img
cp --sparse=always $w/disk.img build/spawn-check/disk.img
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
grep -E "User process crash|Unknown Instruction|\[abi\]" "$OUT/serial.log"
MSYS_NO_PATHCONV=1 wsl -e bash -c 'debugfs -R "cat /spawn.log" /mnt/d/projects/InstantOS/build/spawn-check/disk.img 2>/dev/null' | tee "$OUT/spawn.log"
grep -q "\[spawn\] SCORE pass=[0-9]* fail=0" "$OUT/spawn.log"
