#!/bin/sh
# Renames what a Rust static library calls (tools/rust-port/wrapped-symbols) to
# __wrap_NAME, so that the functions whose types differ between musl and mlibc
# go through tools/rust-port/compat.c (built with -DRUST_COMPAT_DIRECT). Run on
# each of Ladybird's crate libraries after cargo built it; running it again on
# the same file does nothing.
#
#   redirect-archive.sh libfoo.a...
set -e
here="$(dirname "$0")"
OBJCOPY="${OBJCOPY:-llvm-objcopy}"
map="$(mktemp)"
trap 'rm -f "$map"' EXIT
while read -r s; do echo "$s __wrap_$s"; done < "$here/wrapped-symbols" > "$map"
for lib in "$@"; do
  "$OBJCOPY" --redefine-syms="$map" "$lib"
done
