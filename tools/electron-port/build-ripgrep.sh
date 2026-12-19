#!/usr/bin/env bash
# ripgrep 15.0.0 (the version Code - OSS 1.151 bundles) for Zandex, which VS
# Code runs for Quick Open and Search: Rust's musl target linked against mlibc
# (tools/rust-port, as build-rust-smoke.sh). Out: $RG_OUT (~/vscode-port/rg).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
export MLIBC_ROOT="$ROOT/build/mlibc-root"
export PATH="$HOME/.cargo/bin:/usr/lib/llvm-20/bin:$PATH"
SRC="${RG_SRC:-$HOME/vscode-port/ripgrep}" RG_OUT="${RG_OUT:-$HOME/vscode-port/rg}"
[ -d "$SRC" ] || git clone -q --depth 1 -b 15.0.0 https://github.com/BurntSushi/ripgrep "$SRC"
# ripgrep takes jemalloc on 64-bit musl, which does not build against mlibc:
# mlibc's allocator instead (the cfg never matches; Cargo.lock is unchanged).
sed -i 's/cfg(all(target_env = "musl", target_pointer_width = "64"))/cfg(all(target_env = "musl", target_pointer_width = "64", target_vendor = "zandex-none"))/' "$SRC/Cargo.toml"
sed -i 's/#\[cfg(all(target_env = "musl", target_pointer_width = "64"))\]/#[cfg(all(target_env = "musl", target_pointer_width = "64", target_vendor = "zandex-none"))]/' "$SRC/crates/core/main.rs"
chmod +x "$ROOT/tools/rust-port/mlibc-cc"
export CARGO_TARGET_X86_64_UNKNOWN_LINUX_MUSL_LINKER="$ROOT/tools/rust-port/mlibc-cc"
export CARGO_TARGET_X86_64_UNKNOWN_LINUX_MUSL_RUSTFLAGS="-C target-feature=-crt-static -C link-self-contained=no"
export CARGO_TARGET_DIR="$HOME/vscode-port/rg-target"
cargo +1.98.0 build --release --locked --target x86_64-unknown-linux-musl --manifest-path "$SRC/Cargo.toml"
OUT="$CARGO_TARGET_DIR/x86_64-unknown-linux-musl/release/rg"
SYMS="$(llvm-nm "$OUT")"   # not piped into grep -q: SIGPIPE under pipefail
grep -q ' __wrap_sigaction$' <<< "$SYMS" || { echo "rg was not linked through compat.c" >&2; exit 1; }
llvm-strip -o "$RG_OUT" "$OUT"
echo "built $RG_OUT ($(stat -c %s "$RG_OUT") bytes)"
