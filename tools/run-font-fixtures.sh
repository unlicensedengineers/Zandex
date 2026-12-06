#!/usr/bin/env bash
# The UI library's font code on the build machine (Linux or WSL), under
# ASan/UBSan: builds outside/iUserApps/outside/ilibcxx/src/ui/font.cpp with
# the shims of tools/font-fixtures/host against the image's fonts
# (assets/fonts and build/fonts, tools/fetch-fonts.sh) and runs
# tools/font-fixtures/font_test.cpp: glyphs from the font, from each fallback
# font and from none, widths, the cache, files mapped and read, the image
# without the Noto fonts, and Noto Sans CJK's face following LANG. Passes only
# when every run prints "FONT SCORE ... fail=0". PICTURE=out.pgm also writes
# sample lines to look at.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ILIBCXX="$ROOT/outside/iUserApps/outside/ilibcxx"
[ -f "$ROOT/build/fonts/NotoSansCJK-Regular.ttc" ] || { echo "run tools/fetch-fonts.sh first" >&2; exit 2; }
WORK="$(mktemp -d "${TMPDIR:-/tmp}/font-fixtures.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/inc/ui" "$WORK/all" "$WORK/few"
cp -r "$ROOT/tools/font-fixtures/host/." "$WORK/inc/"
cp "$ROOT/outside/iUserApps/graphics-compositor/mlibc/shim/"*.hpp "$WORK/inc/"
cp "$ILIBCXX/include/ui/graphics.hpp" "$WORK/inc/ui/"
cp "$ILIBCXX/include/stb_truetype.h" "$WORK/inc/"
cp "$ROOT"/assets/fonts/*.ttf "$ROOT"/build/fonts/* "$WORK/all/"
cp "$ROOT"/assets/fonts/Inter-*.ttf "$ROOT"/assets/fonts/JetBrainsMono-Regular.ttf "$ROOT/build/fonts/Noto-OFL.txt" "$WORK/few/"

CXX="${CXX:-c++}"
FLAGS=(-std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -isystem "$WORK/inc")
"$CXX" "${FLAGS[@]}" -DFONT_FIXTURE_DIR="\"$WORK/all\"" "$ROOT/tools/font-fixtures/font_test.cpp" "$ILIBCXX/src/ui/font.cpp" -o "$WORK/all-test"
"$CXX" "${FLAGS[@]}" -DFONT_FIXTURE_DIR="\"$WORK/few\"" "$ROOT/tools/font-fixtures/font_test.cpp" "$ILIBCXX/src/ui/font.cpp" -o "$WORK/few-test"

status=0
echo "== files mapped"; "$WORK/all-test" check || status=1
echo "== files read"; FONT_FIXTURE_NO_MMAP=1 "$WORK/all-test" check || status=1
echo "== without the Noto fonts"; "$WORK/few-test" few || status=1
# U+76F4 is drawn differently for Japanese and for Chinese; Latin is not.
ja="$(LANG=ja_JP.UTF-8 "$WORK/all-test" hash 76F4)"; zh="$(LANG=zh_CN.UTF-8 "$WORK/all-test" hash 76F4)"
none="$(env -u LANG "$WORK/all-test" hash 76F4)"; a1="$(LANG=ja_JP.UTF-8 "$WORK/all-test" hash 41)"; a2="$(LANG=zh_CN.UTF-8 "$WORK/all-test" hash 41)"
if [ "$ja" != "$zh" ] && [ "$zh" = "$none" ] && [ "$a1" = "$a2" ]; then
  echo "== LANG picks the CJK face: ok"
else
  echo "== LANG picks the CJK face: FAIL (ja $ja, zh $zh, none $none, A $a1 $a2)"; status=1
fi
[ -z "${PICTURE:-}" ] || "$WORK/all-test" picture "$PICTURE"
[ "$status" = 0 ] && echo "font fixtures: all passed" || echo "font fixtures: FAILED"
exit "$status"
