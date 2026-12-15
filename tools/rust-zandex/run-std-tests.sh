#!/usr/bin/env bash
# Rust's own std tests inside Zandex (plans/native-toolchain.md step 4's check;
# Git Bash on Windows, QEMU with WHPX). The binaries come from hippo:
# `x test library/std --target x86_64-unknown-zandex --stage 1 --no-doc` with
# the target's runner set to a script that keeps each binary instead of running
# it (~/rust-zandex/collect-test.sh), packed with the libstd they link as
# build/std-tests.tar.gz (st/bin, st/lib). The disk holds them under /Users/t/st;
# /autorun.sh runs each one (libtest, 2 threads) and logs its output, then
# prints every "test result" line. Passes when every binary ran and no
# "test result: FAILED" appears; failed tests are listed in std-tests.log.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$ROOT/build/std-tests"   # TESTS_TAR: another st/bin + st/lib tarball
QEMU_DIR="${QEMU_DIR:-/c/Program Files/qemu}"
mkdir -p "$OUT"
MSYS_NO_PATHCONV=1 wsl -e bash -c '
set -e
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
cd /mnt/d/projects/InstantOS
w=$(mktemp -d ~/std-tests.XXXXXX); trap "rm -rf $w" EXIT
mkdir -p $w/stage/Users/t/tmp $w/stage/tmp $w/stage/root
tar -C $w/stage/Users/t -xzf '"${TESTS_TAR:-build/std-tests.tar.gz}"'
cat > $w/stage/autorun.sh <<"AUTORUN"
#!/bin/bash
cd /Users/t
export TMPDIR=/Users/t/tmp HOME=/Users/t RUST_BACKTRACE=0 LD_LIBRARY_PATH=/Users/t/st/lib
L=/Users/t/std-tests.log
{
  for t in st/bin/*; do
    echo "== $(basename $t)"
    (cd /Users/t/tmp && timeout 900 /Users/t/$t --test-threads=2 2>&1); echo "rc=$?"
  done
} > $L 2>&1
{ echo "== summary"; grep "^== \|^test result\|^rc=" $L; echo "== end"; } > $L.sum
cat $L.sum >> $L
sync
AUTORUN
chmod 755 $w/stage/autorun.sh
truncate -s 3G $w/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w/stage $w/disk.img
cp --sparse=always $w/disk.img build/std-tests/disk.img
' || exit 1
cp "$QEMU_DIR/share/edk2-i386-vars.fd" "$OUT/vars.fd"
rm -f "$OUT/serial.log"
"$QEMU_DIR/qemu-system-x86_64.exe" \
  -drive if=pflash,format=raw,readonly=on,file="$QEMU_DIR/share/edk2-x86_64-code.fd" \
  -drive if=pflash,format=raw,file="$OUT/vars.fd" \
  -drive file="${ISO:-$ROOT/build/iboot.iso}",media=cdrom \
  -display none -vga none -device virtio-vga \
  -accel whpx,kernel-irqchip=off -cpu max,vmx=off,svm=off,lmce=off,sgx=off,sgx1=off,sgxlc=off \
  -drive id=d,file="$OUT/disk.img",if=none,format=raw -device ich9-ahci,id=ahci -device ide-hd,drive=d,bus=ahci.0 \
  -device qemu-xhci,id=usb -device usb-kbd,bus=usb.0 -device usb-mouse,bus=usb.0 \
  -fw_cfg name=opt/instantos/autologin,string=root \
  -chardev file,id=s,path="$OUT/serial.log" -serial chardev:s -monitor none \
  -m "${QEMU_MEM:-3G}" -smp "${QEMU_SMP:-2}" -no-reboot &
QPID=$!
readlog() { MSYS_NO_PATHCONV=1 wsl -e bash -c 'debugfs -R "cat /Users/t/std-tests.log" /mnt/d/projects/InstantOS/build/std-tests/disk.img 2>/dev/null'; }
for i in $(seq 1 240); do
  sleep 1
  grep -q "autorun: running" "$OUT/serial.log" 2>/dev/null && break
done
for i in $(seq 1 ${CHECK_POLLS:-360}); do
  sleep 10
  readlog | grep -q "^== end" && break
  kill -0 $QPID 2>/dev/null || break
done
sleep 5
kill $QPID 2>/dev/null; wait $QPID 2>/dev/null
grep -E "User process crash|Unknown Instruction|\[abi\]|\[signal\]" "$OUT/serial.log"
readlog | tee "$OUT/std-tests.log"
grep "^test result" "$OUT/std-tests.log" | sort | uniq -c
grep -q "^== end" "$OUT/std-tests.log" && ! grep -q "test result: FAILED" "$OUT/std-tests.log"
