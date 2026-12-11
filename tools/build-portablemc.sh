#!/usr/bin/env bash
# portablemc for Zandex (plans/java.md step 5): the Minecraft launcher, a Rust
# program since 5.0, built from its tag for x86_64-unknown-linux-musl with
# mlibc as its libc (tools/rust-port: mlibc-cc, compat.c), TLS by rustls/ring
# (ring's C through instantos-cc) with the system's CA bundle. Also the Store
# item `portablemc-cli` (build/portablemc-cli/item: bin/portablemc, a `minecraft`
# script that starts it with Zandex's Java and LWJGL natives, share/).
#
# Prerequisites: rustup with 1.98.0 and the x86_64-unknown-linux-musl target,
# tools/build-mlibc.sh, tools/build-libcxx.sh (libunwind).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
export MLIBC_ROOT="${MLIBC_ROOT:-$BUILD_DIR/mlibc-root}"
WORK_DIR="${WORK_DIR:-$HOME/portablemc-port}"
TAG="${PMC_TAG:-v5.0.6}"
export PATH="$HOME/.cargo/bin:/usr/lib/llvm-20/bin:$PATH"
[ -f "$MLIBC_ROOT/lib/libunwind.a" ] || { echo "no libunwind in $MLIBC_ROOT (tools/build-libcxx.sh)" >&2; exit 2; }

mkdir -p "$WORK_DIR"
src="$WORK_DIR/portablemc-$TAG"
[ -d "$src" ] || git -c advice.detachedHead=false clone -q --depth 1 --branch "$TAG" \
  https://github.com/theorzr/portablemc.git "$src"

chmod +x "$ROOT/tools/rust-port/mlibc-cc"
export CARGO_TARGET_X86_64_UNKNOWN_LINUX_MUSL_LINKER="$ROOT/tools/rust-port/mlibc-cc"
export CARGO_TARGET_X86_64_UNKNOWN_LINUX_MUSL_RUSTFLAGS="-C target-feature=-crt-static -C link-self-contained=no"
# Crates with C in them (ring) compile it for mlibc.
export CC_x86_64_unknown_linux_musl="$ROOT/tools/ladybird-port/instantos-cc"
export AR_x86_64_unknown_linux_musl=llvm-ar
export CARGO_TARGET_DIR="$WORK_DIR/target"
OUT="$CARGO_TARGET_DIR/x86_64-unknown-linux-musl/release"
rm -f "$OUT/portablemc"
cargo +1.98.0 build --release --locked --target x86_64-unknown-linux-musl \
  --manifest-path "$src/Cargo.toml" -p portablemc-cli
syms="$(llvm-nm "$OUT/portablemc")"   # not a pipe into grep -q: pipefail
grep -q ' __wrap_sigaction$' <<< "$syms" ||
  { echo "portablemc was not linked through tools/rust-port/compat.c" >&2; exit 1; }

version="${TAG#v}"
out="$BUILD_DIR/portablemc-cli"   # the Store id: "portablemc" was taken by an app entry
files="$out/item/files"
rm -rf "$out/item"; mkdir -p "$files/bin"
llvm-strip -o "$files/bin/portablemc" "$OUT/portablemc"
cp "$ROOT/tools/portablemc-port/minecraft" "$files/bin/minecraft"
chmod 755 "$files/bin/portablemc" "$files/bin/minecraft"
cat > "$out/item/meta" <<EOF
kind=package
name=portablemc
version=$version-${ITEM_REV:-2}
summary=Minecraft launcher for the terminal
description=portablemc $version installs and starts Minecraft: Mojang's versions, Fabric, Quilt, Forge and NeoForge, signing in with a Microsoft account by a code you enter in any browser. The minecraft command starts it with Zandex's Java and the game's natives built for Zandex.
category=Games
publisher=Théo Rozier
license=Apache-2.0
depends=jdk21,jdk25,lwjgl-natives,jna
icon=cube
tone=green
EOF
printf 'portablemc %s: %s\n' "$version" "$out/item"
