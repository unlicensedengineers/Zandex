#!/usr/bin/env bash
# The native toolchain as Store items (plans/native-toolchain.md step 6; on
# hippo): build/<id>/item/{meta,files} for tools/store/publish-items.sh.
#   llvm   clang, clang++, lld and the binutils-like llvm tools for Zandex
#          (~/zandex-llvm/zandex-llvm-os.tar.gz) with the native sysroot in
#          share/zandex/sysroot; bin/clang.cfg and clang++.cfg point clang at it
#          relative to themselves (<CFGDIR>), so the item works under /usr and
#          under ~/.local alike
#   rust   rustc with std, rustdoc, rustfmt and clippy (~/rust-zandex/os-pkg/rust,
#          package.sh); its linker is the llvm item's clang
#   cargo  cargo, cargo-fmt and cargo-clippy
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
W="${RUST_ZANDEX:-$HOME/rust-zandex}"
LLVM_TAR="${LLVM_TAR:-$HOME/zandex-llvm/zandex-llvm-os.tar.gz}"
R="$W/os-pkg/rust"
[ -f "$LLVM_TAR" ] && [ -x "$R/bin/rustc" ] && [ -x "$R/bin/rustdoc" ] || { echo "run build-zandex-toolchain.sh and package.sh first" >&2; exit 2; }
LLVM_VERSION="${LLVM_VERSION:-20.1.8}"
RUST_VERSION="${RUST_VERSION:-1.98.0}"
CARGO_VERSION="${CARGO_VERSION:-$RUST_VERSION}"   # what `cargo -V` reports

item() { rm -rf "$ROOT/build/$1/item"; mkdir -p "$ROOT/build/$1/item/files"; echo "$ROOT/build/$1/item"; }

# --- llvm
I=$(item llvm); t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
tar -C "$t" -xzf "$LLVM_TAR"
cp -a "$t/llvm/bin" "$t/llvm/lib" "$I/files/"
mkdir -p "$I/files/share/zandex"
cp -a "$t/sysroot" "$I/files/share/zandex/sysroot"
# The C library as built now (the toolchain tarball's copy may be older).
cp -a "$ROOT/build/zandex-root/lib/." "$I/files/share/zandex/sysroot/System/Libraries/"
cp -a "$ROOT/build/zandex-root/include/." "$I/files/share/zandex/sysroot/System/Headers/"
for d in clang clang++; do echo '--sysroot=<CFGDIR>/../share/zandex/sysroot' > "$I/files/bin/$d.cfg"; done
cat > "$I/meta" <<META
kind=package
name=LLVM and Clang
version=$LLVM_VERSION
summary=The C and C++ compilers, the lld linker and LLVM's tools, native to Zandex
description=Clang and clang++ $LLVM_VERSION with lld, llvm-ar, llvm-nm, llvm-objdump and the other LLVM tools, built for x86_64-unknown-zandex, with the native C library's headers and libc++. Programs they build are native Zandex programs. Rust uses clang as its linker.
category=Compilers
publisher=LLVM Project
license=Apache 2.0 with LLVM exception
icon=terminal
tone=grey
META

# --- rust
I=$(item rust)
mkdir -p "$I/files/bin"
for b in rustc rustdoc rustfmt clippy-driver; do cp -a "$R/bin/$b" "$I/files/bin/"; done
cp -a "$R/lib" "$I/files/"
rm -rf "$I/files/lib/rustlib/"{uninstall.sh,install.log,manifest-*,components,rust-installer-version} 2>/dev/null || true
# Debug info off the programs and shared libraries (librustc_driver's is
# ~250 MB); symbols stay, the .rlib files are left alone.
STRIP="${STRIP:-$HOME/zandex-llvm/install/bin/llvm-strip}"
find "$I/files/bin" "$I/files/lib" -maxdepth 1 -type f \( -name '*.so' -o -perm -u+x \) -exec "$STRIP" --strip-debug {} +
find "$I/files/lib/rustlib" -name '*.so' -exec "$STRIP" --strip-debug {} +
cat > "$I/meta" <<META
kind=package
name=Rust
version=$RUST_VERSION
summary=The Rust compiler with the full standard library, rustdoc, rustfmt and clippy
description=rustc $RUST_VERSION for x86_64-unknown-zandex, Zandex's own target, with the whole standard library (files, networking, threads, processes, time, panics that unwind and backtraces), rustdoc, rustfmt and clippy. Programs it builds are native Zandex programs. It links with clang from LLVM and Clang.
category=Languages
publisher=The Rust Project
license=MIT or Apache 2.0
icon=code
tone=amber
depends=llvm
META

# --- cargo
I=$(item cargo)
mkdir -p "$I/files/bin"
for b in cargo cargo-fmt cargo-clippy; do cp -a "$R/bin/$b" "$I/files/bin/"; done
cat > "$I/meta" <<META
kind=package
name=Cargo
version=$CARGO_VERSION
summary=Rust's package manager: builds, tests and gets crates from crates.io
description=cargo for Zandex: new projects, builds, tests, benchmarks, documentation and crates from crates.io over https, proc-macro crates included. cargo fmt and cargo clippy run rustfmt and clippy from Rust.
category=Languages
publisher=The Rust Project
license=MIT or Apache 2.0
icon=terminal
tone=amber
depends=rust
META
du -sh "$ROOT"/build/{llvm,rust,cargo}/item/files
