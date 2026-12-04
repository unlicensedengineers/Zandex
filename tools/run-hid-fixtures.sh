#!/usr/bin/env bash
# Build and run the host-side HID report-descriptor fixture tests.
#
# These tests exercise the kernel's pure HID parsers
# (include/drivers/hid/hid_report.hpp): where a Consumer Control interface
# carries Mute and Volume Up/Down (bitfields, arrays, report IDs), where a
# report-protocol mouse has its buttons, X/Y, wheel and pan (real mice's
# descriptors: Logitech c077, a Unifying receiver, 16-bit gaming mice, a
# Microsoft tilt wheel, QEMU's usb-mouse), how their reports decode, and
# that malformed or random descriptors are rejected
# without reading out of bounds. Built with AddressSanitizer and UBSan when
# the compiler has them (SANITIZE=0 turns them off). No QEMU, OVMF, or
# kernel build required.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build/hid-fixtures}"
CXX="${CXX:-clang++}"
SRC="$ROOT/tools/hid-fixtures/hid_fixture_tests.cpp"
BIN="$BUILD_DIR/hid_fixture_tests"

if ! command -v "$CXX" >/dev/null 2>&1; then
  printf 'error: host C++ compiler "%s" not found (set CXX=...)\n' "$CXX" >&2
  exit 2
fi

mkdir -p "$BUILD_DIR"

FLAGS=(-std=c++23 -O1 -g -Wall -Wextra -I"$ROOT/include")
SAN=(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer)
printf 'building HID fixture tests with %s\n' "$CXX"
if [ "${SANITIZE:-1}" = 1 ] && "$CXX" "${FLAGS[@]}" "${SAN[@]}" "$SRC" -o "$BIN" 2>/dev/null; then
  printf '(with AddressSanitizer and UBSan)\n'
else
  "$CXX" "${FLAGS[@]}" "$SRC" -o "$BIN"
fi

printf 'running HID fixture tests\n'
"$BIN"
