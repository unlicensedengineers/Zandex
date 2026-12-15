#!/usr/bin/env bash
# The native C library in the OS (plans/native-toolchain.md step 1; Git Bash on
# Windows, QEMU with WHPX): builds libc_check.c against build/zandex-root (WSL),
# so it is a native program, puts it in /Users/t on an ext4 root with an
# /autorun.sh that runs it, boots build/iboot.iso (built with the library in
# /System/Libraries) and reads its log off the disk (debugfs). Passes only with
# "[zlibc] SCORE ... fail=0".
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$ROOT/build/zandex-libc-check"
QEMU_DIR="${QEMU_DIR:-/c/Program Files/qemu}"
mkdir -p "$OUT"
MSYS_NO_PATHCONV=1 wsl -e bash -c '
set -e
export PATH=/usr/lib/llvm-20/bin:/usr/sbin:/usr/bin:/sbin:/bin
cd /mnt/d/projects/InstantOS
w=$(mktemp -d ~/zandex-libc-check.XXXXXX); trap "rm -rf $w" EXIT
mkdir -p $w/stage/Users/t $w/stage/tmp $w/stage/root
S=build/zandex-root
clang --target=x86_64-unknown-elf -ffreestanding -fPIE -fno-stack-protector -O1 -Wall -nostdlibinc -isystem $S/include -D_GNU_SOURCE \
  --target=x86_64-unknown-elf -pie -nostdlib -fuse-ld=lld -L$S/lib -Wl,--dynamic-linker,/System/Libraries/ld-zandex.so $S/lib/crt1.o \
  tools/zandex-libc-check/libc_check.c -lc -lm -o $w/stage/Users/t/libc-check
# The C++ check, cross-compiled on hippo by the Zandex clang (cxx_check.cpp), when copied here.
cxx=""
if [ -f build/zandex-cxx/hello ]; then
  cp build/zandex-cxx/hello $w/stage/Users/t/cxx-check; chmod 755 $w/stage/Users/t/cxx-check
  cxx="/Users/t/cxx-check >> /Users/t/zlibc.log 2>\&1; echo rc=\$? >> /Users/t/zlibc.log\n"
fi
printf "#!/bin/bash\ncd /Users/t && /Users/t/libc-check > /Users/t/zlibc.log 2>&1\necho rc=\$? >> /Users/t/zlibc.log\n$cxx""sync\n" > $w/stage/autorun.sh
chmod 755 $w/stage/Users/t/libc-check $w/stage/autorun.sh
truncate -s 128M $w/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w/stage $w/disk.img
cp --sparse=always $w/disk.img build/zandex-libc-check/disk.img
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
MSYS_NO_PATHCONV=1 wsl -e bash -c 'debugfs -R "cat /Users/t/zlibc.log" /mnt/d/projects/InstantOS/build/zandex-libc-check/disk.img 2>/dev/null' | tee "$OUT/zlibc.log"
grep -q "\[zlibc\] SCORE pass=[0-9]* fail=0" "$OUT/zlibc.log" || exit 1
[ ! -f "$ROOT/build/zandex-cxx/hello" ] || { grep -q "\[zcxx\] static destructor ran" "$OUT/zlibc.log" && grep -q "\[zcxx\] SCORE pass=[0-9]* fail=0" "$OUT/zlibc.log"; }
