#!/usr/bin/env bash
# LLVM inside Zandex (plans/native-toolchain.md step 3; Git Bash on Windows,
# QEMU with WHPX): unpacks build/zandex-llvm-os.tar.gz (tools/zandex-llvm-check/
# package.sh on hippo) onto an ext4 root under /Users/t, with an /autorun.sh in
# which the native clang compiles and links hello.c and the C++ check
# (tools/zandex-libc-check/cxx_check.cpp) and runs them. Passes only when both
# report and "[zcxx] SCORE ... fail=0".
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$ROOT/build/zandex-llvm-check"
QEMU_DIR="${QEMU_DIR:-/c/Program Files/qemu}"
mkdir -p "$OUT"
MSYS_NO_PATHCONV=1 wsl -e bash -c '
set -e
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
cd /mnt/d/projects/InstantOS
w=$(mktemp -d ~/zandex-llvm-check.XXXXXX); trap "rm -rf $w" EXIT
mkdir -p $w/stage/Users/t/tmp $w/stage/tmp $w/stage/root
tar -C $w/stage/Users/t -xzf build/zandex-llvm-os.tar.gz
cp tools/zandex-llvm-check/hello.c tools/zandex-libc-check/cxx_check.cpp $w/stage/Users/t/
cat > $w/stage/autorun.sh <<"AUTORUN"
#!/bin/bash
cd /Users/t
export PATH=/Users/t/llvm/bin:$PATH TMPDIR=/Users/t/tmp
L=/Users/t/zllvm.log
{
  echo "== clang --version"; clang --version; echo v1=$?
  clang --version | cat; echo v2=$?
  clang --version > /Users/t/v.txt; echo v3=$?; cat /Users/t/v.txt
  echo "== probes"; clang -v 2>&1 | head -3; echo p1=$?
  echo "int probe_e;" > p.c; clang -E p.c; echo p2=$?
  clang -E p.c -o p.i; echo p3=$?; cat p.i | tail -2
  llvm-nm --version; echo p4=$?; llvm-size --version 2>&1; echo p5=$?
  echo "== hello.c"; time clang --sysroot=/Users/t/sysroot -O2 hello.c -o hello-c; echo cc=$?
  ./hello-c one two; echo rc=$?
  echo "== cxx_check.cpp"; time clang++ --sysroot=/Users/t/sysroot -O2 -std=c++20 cxx_check.cpp -o cxx-check; echo cxx=$?
  ./cxx-check; echo rc=$?
} > $L 2>&1
sync
AUTORUN
chmod 755 $w/stage/autorun.sh
truncate -s 1G $w/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w/stage $w/disk.img
cp --sparse=always $w/disk.img build/zandex-llvm-check/disk.img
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
for i in $(seq 1 600); do sleep 2; MSYS_NO_PATHCONV=1 wsl -e bash -c "debugfs -R \"cat /Users/t/zllvm.log\" /mnt/d/projects/InstantOS/build/zandex-llvm-check/disk.img 2>/dev/null" | grep -q "^rc=.*" && [ "$(MSYS_NO_PATHCONV=1 wsl -e bash -c "debugfs -R \"cat /Users/t/zllvm.log\" /mnt/d/projects/InstantOS/build/zandex-llvm-check/disk.img 2>/dev/null" | grep -c "^rc=")" = 2 ] && break; done; sleep 5
kill $QPID 2>/dev/null; wait $QPID 2>/dev/null
grep -E "User process crash|Unknown Instruction|\[abi\]|\[signal\]" "$OUT/serial.log"
MSYS_NO_PATHCONV=1 wsl -e bash -c 'debugfs -R "cat /Users/t/zllvm.log" /mnt/d/projects/InstantOS/build/zandex-llvm-check/disk.img 2>/dev/null' | tee "$OUT/zllvm.log"
grep -q "\[zllvm\] built by clang inside Zandex" "$OUT/zllvm.log" && grep -q "clang version 20.1.8" "$OUT/zllvm.log" && grep -q "\[zcxx\] static destructor ran" "$OUT/zllvm.log" && grep -q "\[zcxx\] SCORE pass=[0-9]* fail=0" "$OUT/zllvm.log"
