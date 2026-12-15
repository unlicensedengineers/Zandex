#!/usr/bin/env bash
# Rust's std for x86_64-unknown-zandex (plans/native-toolchain.md step 4), on
# hippo: rust-src's library/ (Rust 1.98.0) copied to ~/rust-zandex/library and
# patched (tools/rust-zandex/patch-library.py), then a crate built with
# -Zbuild-std against it (RUSTC_BOOTSTRAP; cargo reads the copy through
# __CARGO_TESTS_ONLY_SRC_ROOT). Usage: build-rust-zandex.sh [CRATE_DIR [cargo args]]
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
W="${RUST_ZANDEX:-$HOME/rust-zandex}"
source "$HOME/.cargo/env"
SRC="$(rustc --print sysroot)/lib/rustlib/src/rust"
if [ ! -f "$W/src-root/library/.zandex-patched" ] || [ "${FRESH:-0}" = 1 ]; then
  rm -rf "$W/src-root" "$W/target"; mkdir -p "$W/src-root"
  cp -a "$SRC/library" "$W/src-root/"
  python3 "$ROOT/tools/rust-zandex/patch-library.py" "$W/src-root/library"
  touch "$W/src-root/library/.zandex-patched"
fi
export PATH="$ROOT/tools/rust-zandex:$PATH" RUSTC_BOOTSTRAP=1
export __CARGO_TESTS_ONLY_SRC_ROOT="$W/src-root/library"
export RUSTFLAGS="${RUSTFLAGS:-} -A unexpected_cfgs"
CRATE="${1:-$ROOT/tools/rust-zandex/std-check}"; shift || true
cd "$CRATE"
cargo build --release -Zjson-target-spec -Zbuild-std=std,panic_unwind \
  --target "$ROOT/tools/rust-zandex/x86_64-unknown-zandex.json" --target-dir "$W/target" "$@"
