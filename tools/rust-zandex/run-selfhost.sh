#!/usr/bin/env bash
# rustc builds itself inside Zandex (plans/native-toolchain.md step 6; Linux with
# KVM: hippo). The ext4 root holds, under /Users/t:
#   rust/    rustc, std and cargo for Zandex (package.sh), the stage0 compiler
#   llvm/    the native clang and lld (tools/build-zandex-toolchain.sh) with
#            clang.cfg/clang++.cfg naming sysroot/, so `clang` links like the
#            cross compiler did
#   llvm22/  Rust's LLVM 22 built for Zandex by tools/build-rustc-zandex.sh
#            (llvm-config, headers, static libraries): rustc_llvm links it
#   src/     the patched rustc 1.98.0 source with its vendored crates
#            (without build/ and src/llvm-project), and a bootstrap.toml with
#            build = host = target = x86_64-unknown-zandex, local-rebuild
# There is no Python in Zandex, so /autorun.sh does what x.py does: builds
# bootstrap with cargo (bootstrap.py's environment), then runs
# `bootstrap build --stage 1 library`, which makes the stage1 rustc from the
# stage0 one and std with it; the new rustc then compiles and runs hello.rs.
# Progress lines go to the serial log as "ZSELF ...". Passes only when hello.rs
# built by the stage1 compiler prints its line.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
W="${RUST_ZANDEX:-$HOME/rust-zandex}"
SRC="$W/rustc-1.98.0-src"
L22="$SRC/build/x86_64-unknown-zandex/llvm"
OUT="${OUT_DIR:-$W/selfhost}"
ISO="${ISO:-$ROOT/build/iboot.iso}"
JOBS="${JOBS:-4}"
mkdir -p "$OUT"
for f in "$ISO" "$W/zandex-rust-os.tar.gz" "$HOME/zandex-llvm/zandex-llvm-os.tar.gz" "$L22/bin/llvm-config"; do
  [ -e "$f" ] || { echo "missing $f" >&2; exit 2; }
done

w=$(mktemp -d "$HOME/selfhost.XXXXXX"); trap 'rm -rf "$w"' EXIT
T="$w/stage/Users/t"
mkdir -p "$T/tmp" "$w/stage/tmp" "$w/stage/root" "$T/llvm22"
tar -C "$T" -xzf "$HOME/zandex-llvm/zandex-llvm-os.tar.gz"
tar -C "$T" -xzf "$W/zandex-rust-os.tar.gz"
for d in clang clang++; do echo "--sysroot=/Users/t/sysroot" > "$T/llvm/bin/$d.cfg"; done
# The C library as built now (the toolchain tarball's copy may be older).
cp -a "$ROOT/build/zandex-root/lib/." "$T/sysroot/System/Libraries/"
cp -a "$ROOT/build/zandex-root/include/." "$T/sysroot/System/Headers/"
mkdir -p "$T/llvm22/bin"
cp "$L22/bin/llvm-config" "$T/llvm22/bin/"
cp -a "$L22/include" "$T/llvm22/"
mkdir -p "$T/llvm22/lib"
cp -a "$L22"/lib/*.a "$T/llvm22/lib/"
mkdir -p "$T/src"
tar -C "$SRC" --exclude=./build --exclude=./src/llvm-project --exclude=./bootstrap.toml -cf - . | tar -C "$T/src" -xf -
[ -d "$T/src/compiler" ] || { echo "source copy failed" >&2; exit 1; }
mkdir -p "$T/src/src/llvm-project"
cp "$ROOT/tools/rust-zandex/hello.rs" "$T/"
cat > "$T/src/bootstrap.toml" <<TOML
change-id = "ignore"
[llvm]
download-ci-llvm = false
link-shared = false
[build]
build = "x86_64-unknown-zandex"
host = ["x86_64-unknown-zandex"]
target = ["x86_64-unknown-zandex"]
rustc = "/Users/t/rust/bin/rustc"
cargo = "/Users/t/rust/bin/cargo"
local-rebuild = true
extended = false
docs = false
vendor = true
optimized-compiler-builtins = false
jobs = $JOBS
[rust]
channel = "stable"
lld = false
llvm-tools = false
debuginfo-level = 0
codegen-backends = ["llvm"]
codegen-tests = false   # no FileCheck in the OS
compress-debuginfo = "off"   # the in-OS lld has no zlib
[target.x86_64-unknown-zandex]
llvm-config = "/Users/t/llvm22/bin/llvm-config"
cc = "/Users/t/llvm/bin/clang"
cxx = "/Users/t/llvm/bin/clang++"
ar = "/Users/t/llvm/bin/llvm-ar"
ranlib = "/Users/t/llvm/bin/llvm-ranlib"
linker = "/Users/t/llvm/bin/clang"
crt-static = false
TOML
cat > "$w/stage/autorun.sh" <<AUTORUN
#!/bin/bash
say() { echo "\$*"; echo "\$*" > /dev/console; }
cd /Users/t/src
export PATH=/Users/t/rust/bin:/Users/t/llvm/bin:\$PATH TMPDIR=/Users/t/tmp HOME=/Users/t CARGO_HOME=/Users/t/.cargo
# cc-rs looks for "cc" (build scripts of bootstrap's own crates) without these.
export CC=/Users/t/llvm/bin/clang CXX=/Users/t/llvm/bin/clang++ AR=/Users/t/llvm/bin/llvm-ar RANLIB=/Users/t/llvm/bin/llvm-ranlib
L=/Users/t/selfhost.log
{
  say "ZSELF begin \$(date +%s)"
  /Users/t/llvm22/bin/llvm-config --version --host-target --link-static --system-libs; echo lc=\$?
  say "ZSELF bootstrap"
  ( export RUSTC_BOOTSTRAP=1 CARGO_TARGET_DIR=build/bootstrap \\
      RUSTFLAGS="-Zallow-features= -C target-feature=-crt-static -C linker=/Users/t/llvm/bin/clang -Wrust_2018_idioms -Wunused_lifetimes"
    time cargo build --jobs=$JOBS --manifest-path src/bootstrap/Cargo.toml -Zroot-dir=/Users/t/src --frozen ); r=\$?
  say "ZSELF bootstrap=\$r \$(date +%s)"
  time build/bootstrap/debug/bootstrap build --stage 1 library; r=\$?
  say "ZSELF stage1=\$r \$(date +%s)"
  S=build/x86_64-unknown-zandex/stage1
  \$S/bin/rustc -vV
  \$S/bin/rustc -O /Users/t/hello.rs -o /Users/t/hello1; echo c1=\$?
  /Users/t/hello1 built by stage1 | tee /Users/t/hello1.out
  say "ZSELF hello: \$(cat /Users/t/hello1.out)"
  say "ZSELF end \$(date +%s)"
} > \$L 2>&1
sync
AUTORUN
chmod 755 "$w/stage/autorun.sh"
ln -sf clang "$T/llvm/bin/cc"; ln -sf clang++ "$T/llvm/bin/c++"   # what build scripts look for by name
du -sh "$w/stage"
truncate -s "${DISK_SIZE:-40G}" "$OUT/disk.img"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d "$w/stage" "$OUT/disk.img" || exit 1
rm -rf "$w"; trap - EXIT

OVMF_CODE="${OVMF_CODE:-/usr/share/edk2/x64/OVMF_CODE.4m.fd}"
cp "${OVMF_VARS_SRC:-/usr/share/edk2/x64/OVMF_VARS.4m.fd}" "$OUT/vars.fd"
rm -f "$OUT/serial.log"
timeout "${CHECK_TIMEOUT:-21600}" qemu-system-x86_64 \
  -drive if=pflash,format=raw,readonly=on,file="$OVMF_CODE" -drive if=pflash,format=raw,file="$OUT/vars.fd" \
  -drive file="$ISO",media=cdrom -display none -vga std -accel kvm -cpu host \
  -device ich9-ahci,id=ahci -drive id=d0,file="$OUT/disk.img",if=none,format=raw -device ide-hd,drive=d0,bus=ahci.0 \
  -fw_cfg name=opt/instantos/autologin,string=root \
  -chardev file,id=serial0,path="$OUT/serial.log" -serial chardev:serial0 -monitor none \
  -m "${QEMU_MEM:-8G}" -smp "${QEMU_SMP:-5}" -no-reboot &
QPID=$!
while kill -0 $QPID 2>/dev/null; do
  grep -aq "ZSELF end" "$OUT/serial.log" 2>/dev/null && { sleep 10; break; }
  sleep 10
done
kill $QPID 2>/dev/null; wait $QPID 2>/dev/null
grep -a "ZSELF\|User process crash\|\[abi\]" "$OUT/serial.log"
debugfs -R "cat /Users/t/selfhost.log" "$OUT/disk.img" 2>/dev/null > "$OUT/selfhost.log"
grep -aq "ZSELF hello: \[zrustc\] built by rustc inside Zandex" "$OUT/serial.log"
