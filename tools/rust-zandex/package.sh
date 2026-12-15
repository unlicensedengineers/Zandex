#!/usr/bin/env bash
# rustc (with rustdoc), std, cargo, rustfmt and clippy for Zandex (tools/build-rustc-zandex.sh's dist) installed
# under rust/ and packed as ~/rust-zandex/zandex-rust-os.tar.gz, which
# tools/rust-zandex/run-rustc-check.sh unpacks at /Users/t (on hippo).
set -euo pipefail
W="${RUST_ZANDEX:-$HOME/rust-zandex}"
D="$W/rustc-1.98.0-src/build/dist"
P="$W/os-pkg"
rm -rf "$P"; mkdir -p "$P/rust"; cd "$P"
for c in rustc rust-std cargo rustfmt clippy; do
  tar -xJf "$D/$c-1.98.0-x86_64-unknown-zandex.tar.xz"
  "./$c-1.98.0-x86_64-unknown-zandex/install.sh" --prefix="$P/rust" --disable-ldconfig >/dev/null
  rm -rf "$c-1.98.0-x86_64-unknown-zandex"
done
rm -rf rust/share/doc rust/share/man
tar -czf "$W/zandex-rust-os.tar.gz" rust
ls -la "$W/zandex-rust-os.tar.gz"
