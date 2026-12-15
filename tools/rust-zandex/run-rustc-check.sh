#!/usr/bin/env bash
# rustc and cargo inside Zandex (plans/native-toolchain.md step 5; Git Bash on
# Windows, QEMU with WHPX): unpacks build/zandex-rust-os.tar.gz (rustc, std and
# cargo for x86_64-unknown-zandex, tools/build-rustc-zandex.sh) and
# build/zandex-llvm-os.tar.gz (the native clang and sysroot, the linker) onto an
# ext4 root under /Users/t. Its /autorun.sh compiles hello.rs with rustc, makes
# and runs a cargo project, then builds the std check (std-check/) with cargo
# and runs it. Passes only when all of it reports and "[zrust] SCORE ... fail=0".
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$ROOT/build/rustc-check"
QEMU_DIR="${QEMU_DIR:-/c/Program Files/qemu}"
mkdir -p "$OUT"
MSYS_NO_PATHCONV=1 wsl -e bash -c '
set -e
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
cd /mnt/d/projects/InstantOS
w=$(mktemp -d ~/rustc-check.XXXXXX); trap "rm -rf $w" EXIT
mkdir -p $w/stage/Users/t/tmp $w/stage/tmp $w/stage/root
tar -C $w/stage/Users/t -xzf build/zandex-llvm-os.tar.gz
tar -C $w/stage/Users/t -xzf build/zandex-rust-os.tar.gz
cp tools/rust-zandex/hello.rs $w/stage/Users/t/
cp -r tools/rust-zandex/std-check $w/stage/Users/t/std-check
cat > $w/stage/autorun.sh <<"AUTORUN"
#!/bin/bash
cd /Users/t
export PATH=/Users/t/rust/bin:/Users/t/llvm/bin:$PATH TMPDIR=/Users/t/tmp HOME=/Users/t CARGO_HOME=/Users/t/.cargo
export RUSTFLAGS="-C link-arg=--sysroot=/Users/t/sysroot"
L=/Users/t/zrustc.log
{
  echo "== rustc -vV"; rustc -vV; echo v1=$?
  echo "== cargo -V"; cargo -V; echo v2=$?
  echo "== hello.rs"; time rustc -O $RUSTFLAGS hello.rs -o hello-rs; echo c1=$?
  ./hello-rs one two; echo r1=$?
  echo "== cargo new"; cargo new --vcs none app; echo c2=$?
  (cd app && time cargo run --offline -- x; echo r2=$?)
  echo "== std-check"; (cd std-check && time cargo build --release --offline; echo c3=$?)
  ./std-check/target/release/std-check; echo r3=$?
  echo "== end"
} > $L 2>&1
sync
AUTORUN
chmod 755 $w/stage/autorun.sh
truncate -s 3G $w/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w/stage $w/disk.img
cp --sparse=always $w/disk.img build/rustc-check/disk.img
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
readlog() { MSYS_NO_PATHCONV=1 wsl -e bash -c 'debugfs -R "cat /Users/t/zrustc.log" /mnt/d/projects/InstantOS/build/rustc-check/disk.img 2>/dev/null'; }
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
readlog | tee "$OUT/zrustc.log"
grep -q "\[zrustc\] built by rustc inside Zandex: os zandex" "$OUT/zrustc.log" && grep -q "^r2=0" "$OUT/zrustc.log" \
  && grep -q "\[zrust\] SCORE pass=[0-9]* fail=0" "$OUT/zrustc.log"
