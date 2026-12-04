#!/usr/bin/env bash
# Host tests of the read-only NTFS driver (src/fs/ntfs/ntfs.cpp) and the
# mount-name helpers (include/fs/partition/mount_names.hpp).
#
# Builds the golden images with mkntfs + ntfs-3g (tools/ntfs-fixtures/
# make-images.sh: needs ntfs-3g, sudo for its FUSE mounts, python3, setfattr;
# SKIP_IMAGES=1 reuses build/ntfs-fixtures), compiles the real driver for the
# host with AddressSanitizer and UBSan (SANITIZE=0 turns them off) and runs
# tools/ntfs-fixtures/ntfs_tests.cpp: every file of every image against
# ntfs-3g's manifest, feature checks, then FUZZ (default 3000) damaged images.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${OUT:-$ROOT/build/ntfs-fixtures}"
CXX="${CXX:-clang++}"
FUZZ="${FUZZ:-3000}"

if [ "${SKIP_IMAGES:-0}" != 1 ]; then
  OUT="$OUT" bash "$ROOT/tools/ntfs-fixtures/make-images.sh"
fi
mkdir -p "$OUT"
# Windows' compressor output (LZNT1, XPRESS Huffman, WOF streams): made on
# Windows (from WSL through powershell.exe) when missing; without it those
# checks are skipped.
if [ ! -f "$OUT/vectors/wofmix.wof4096" ] && command -v powershell.exe >/dev/null 2>&1; then
  powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$(wslpath -w "$ROOT/tools/ntfs-fixtures/make-vectors.ps1")" \
    "$(wslpath -w "$OUT/vectors")" || true
fi
if [ -f "$OUT/vectors/wofmix.wof4096" ] && { [ "${SKIP_IMAGES:-0}" != 1 ] || [ ! -f "$OUT/wof.img" ]; }; then
  OUT="$OUT" bash "$ROOT/tools/ntfs-fixtures/make-wof-image.sh"
fi

FLAGS=(-std=c++23 -O1 -g -Wall -Wextra -I"$ROOT/include")
SAN=(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
SRCS=("$ROOT/tools/ntfs-fixtures/ntfs_tests.cpp" "$ROOT/src/fs/ntfs/ntfs.cpp")
BIN="$OUT/ntfs_tests"
printf 'building NTFS fixture tests with %s\n' "$CXX"
if [ "${SANITIZE:-1}" = 1 ] && "$CXX" "${FLAGS[@]}" "${SAN[@]}" "${SRCS[@]}" -o "$BIN"; then
  printf '(with AddressSanitizer and UBSan)\n'
else
  "$CXX" "${FLAGS[@]}" "${SRCS[@]}" -o "$BIN"
fi

printf 'running NTFS fixture tests\n'
"$BIN" "$OUT" "$FUZZ"
