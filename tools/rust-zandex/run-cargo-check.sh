#!/usr/bin/env bash
# cargo inside Zandex with crates from crates.io (plans/native-toolchain.md step
# 5; Git Bash on Windows, QEMU with WHPX and user networking): the same disk as
# run-rustc-check.sh plus cargo-check/, a package that depends on serde (with its
# derive, a proc-macro crate from crates.io), serde_json and zmacro (a
# proc-macro of its own). Its /autorun.sh fetches the dependencies over https,
# runs the package and `cargo test` (unit tests, an integration test, a
# should_panic). Passes only when the program prints its line and the tests
# report no failures.
set -uo pipefail
# FROM_STORE=1: no toolchain on the disk; the autorun installs cargo (with rust
# and llvm) from the real Store into /usr first and builds with that.
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$ROOT/build/cargo-check"
QEMU_DIR="${QEMU_DIR:-/c/Program Files/qemu}"
mkdir -p "$OUT"
MSYS_NO_PATHCONV=1 FROM_STORE="${FROM_STORE:-0}" WSLENV=FROM_STORE wsl -e bash -c '
set -e
export PATH=/usr/sbin:/usr/bin:/sbin:/bin
cd /mnt/d/projects/InstantOS
w=$(mktemp -d ~/cargo-check.XXXXXX); trap "rm -rf $w" EXIT
mkdir -p $w/stage/Users/t/tmp $w/stage/tmp $w/stage/root
if [ "$FROM_STORE" != 1 ]; then
  tar -C $w/stage/Users/t -xzf build/zandex-llvm-os.tar.gz
  tar -C $w/stage/Users/t -xzf build/zandex-rust-os.tar.gz
fi
cp tools/rust-zandex/hello.rs $w/stage/Users/t/
cp -r tools/rust-zandex/cargo-check $w/stage/Users/t/zcheck
cat > $w/stage/autorun.sh <<"AUTORUN"
#!/bin/bash
cd /Users/t
export TMPDIR=/Users/t/tmp HOME=/Users/t CARGO_HOME=/Users/t/.cargo
export CARGO_HTTP_CAINFO=/etc/ssl/certs/ca-certificates.crt CARGO_NET_RETRY=5
L=/Users/t/zcargo.log
if [ -x /Users/t/rust/bin/rustc ]; then
  export PATH=/Users/t/rust/bin:/Users/t/llvm/bin:$PATH
  export RUSTFLAGS="-C link-arg=--sysroot=/Users/t/sysroot"
fi
{
  if [ ! -x /Users/t/rust/bin/rustc ]; then
    echo "== store"; store refresh; time store install cargo; echo s1=$?
    rustc -V; cargo -V; clang --version | head -1
  fi
  echo "== net"; cat /etc/resolv.conf
  echo "== fetch"; (cd zcheck && time cargo fetch; echo f1=$?)
  echo "== run"; (cd zcheck && time cargo run --offline; echo r1=$?)
  echo "== test"; (cd zcheck && time cargo test --offline 2>&1; echo t1=$?)
  echo "== end"
} > $L 2>&1
sync
AUTORUN
chmod 755 $w/stage/autorun.sh
truncate -s 3G $w/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w/stage $w/disk.img
cp --sparse=always $w/disk.img build/cargo-check/disk.img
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
  -netdev user,id=n0 -device virtio-net-pci,netdev=n0 \
  -fw_cfg name=opt/instantos/autologin,string=root \
  -chardev file,id=s,path="$OUT/serial.log" -serial chardev:s -monitor none \
  -m "${QEMU_MEM:-3G}" -smp "${QEMU_SMP:-2}" -no-reboot &
QPID=$!
readlog() { MSYS_NO_PATHCONV=1 wsl -e bash -c 'debugfs -R "cat /Users/t/zcargo.log" /mnt/d/projects/InstantOS/build/cargo-check/disk.img 2>/dev/null'; }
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
readlog | tee "$OUT/zcargo.log"
grep -q "^\[zcargo\] hello from Point {\"x\":7,\"y\":8,\"name\":\"zandex\"}" "$OUT/zcargo.log" \
  && grep -q "^t1=0" "$OUT/zcargo.log" && ! grep -q "test result: FAILED" "$OUT/zcargo.log"
