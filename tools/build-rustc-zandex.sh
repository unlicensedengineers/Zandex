#!/usr/bin/env bash
# rustc and cargo for Zandex itself (plans/native-toolchain.md step 5), on hippo:
# Rust 1.98.0's source with tools/rust-zandex/patch-rustc.py, bootstrapped with
# the installed 1.98.0 (local-rebuild) and cross-compiled for
# x86_64-unknown-zandex by the Zandex toolchain (tools/build-zandex-toolchain.sh).
# LLVM 22 (rustc's own) is built twice: for the Linux stage1 compiler and for
# Zandex. Usage: build-rustc-zandex.sh [x.py args] (default: dist of rustc,
# rust-std and cargo for the target).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
W="${RUST_ZANDEX:-$HOME/rust-zandex}"
Z="${ZANDEX_LLVM:-$HOME/zandex-llvm}"
VER=1.98.0
SHA=271fa73d8174f53d713c46a8310da7bf7cfdcfb8b7cfd1c2b74b84a83ae9fb1e
SRC="$W/rustc-$VER-src"
source "$HOME/.cargo/env"
mkdir -p "$W"; cd "$W"
if [ ! -d "$SRC" ]; then
  [ -f rustc-$VER-src.tar.xz ] || curl -sSLO https://static.rust-lang.org/dist/rustc-$VER-src.tar.xz
  echo "$SHA  rustc-$VER-src.tar.xz" | sha256sum -c -
  tar -xf rustc-$VER-src.tar.xz
fi
python3 "$ROOT/tools/rust-zandex/patch-rustc.py" "$SRC"
T="$ROOT/tools/rust-zandex"
cat > "$SRC/bootstrap.toml" <<TOML
change-id = "ignore"
[llvm]
download-ci-llvm = false
targets = "X86"
experimental-targets = ""
ninja = true
static-libstdcpp = false
[build]
build = "x86_64-unknown-linux-gnu"
host = ["x86_64-unknown-zandex"]
target = ["x86_64-unknown-zandex"]
rustc = "$(rustup which rustc)"
cargo = "$(rustup which cargo)"
local-rebuild = true
extended = true
tools = ["cargo", "src", "rustdoc", "rustfmt", "clippy"]
docs = false
vendor = true
# cargo links OpenSSL, curl, libgit2, libssh2 and zlib statically, built from source.
cargo-native-static = true
jobs = ${JOBS:-6}
[rust]
channel = "stable"
lld = false
llvm-tools = false
debuginfo-level = 0
codegen-backends = ["llvm"]
[target.x86_64-unknown-linux-gnu]
cc = "/usr/lib/llvm-20/bin/clang"
cxx = "/usr/lib/llvm-20/bin/clang++"
[target.x86_64-unknown-zandex]
cc = "$T/zandex-cc"
cxx = "$T/zandex-c++"
ar = "$Z/install/bin/llvm-ar"
ranlib = "$Z/install/bin/llvm-ranlib"
linker = "$T/zandex-cc"
crt-static = false
# `x test library/std --target x86_64-unknown-zandex --stage 1 --no-doc` keeps
# the test binaries (tools/rust-zandex/collect-test.sh) for run-std-tests.sh.
runner = "$T/collect-test.sh"
TOML
cd "$SRC"
export PATH="$T:$PATH"
if [ $# -eq 0 ]; then set -- dist rustc rust-std cargo rustfmt clippy; fi
python3 x.py "$@"
