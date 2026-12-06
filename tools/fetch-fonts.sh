#!/usr/bin/env bash
# Fetch the fallback fonts (Noto, SIL Open Font License) the UI library draws
# every character with that Inter and JetBrains Mono lack: more Latin, Greek
# and Cyrillic, symbols, mathematics, emoji in one colour, Chinese, Japanese
# and Korean, Armenian, Georgian and Thai. They land in build/fonts; CMake
# puts what is there into the initrd as /System/Assets/fonts/NAME (rerun cmake
# after fetching), and src/ui/font.cpp (ilibcxx) lists them in the order they
# are asked. Each file is pinned to an upstream commit and checked against its
# SHA-256, so a changed file fails here instead of in the image.
# FONTS_FORCE=1 downloads again. Runs in Git Bash or WSL (curl, sha256sum).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="${OUT_DIR:-$ROOT/build/fonts}"
NOTO="https://github.com/notofonts/notofonts.github.io/raw/1849072fd17c2f59a818adde39331cddbbf77bec/fonts"
CJK="https://github.com/notofonts/noto-cjk/raw/523d033d6cb47f4a80c58a35753646f5c3608a78"
GOOGLE="https://github.com/google/fonts/raw/4662aa00aa3cbe69de11428b65ead922c2ab9683/ofl"

# name | url | sha256
FONTS="
NotoSans-Regular.ttf|$NOTO/NotoSans/hinted/ttf/NotoSans-Regular.ttf|478c558ea716033cd60c03438f628dfa75694dcf6b5f6d505a2f05fd2b4f3823
NotoSansSymbols-Regular.ttf|$NOTO/NotoSansSymbols/hinted/ttf/NotoSansSymbols-Regular.ttf|d0e98e9a2c046594c5021437273943be7e79e0fd980fde125279e22302212595
NotoSansSymbols2-Regular.ttf|$NOTO/NotoSansSymbols2/hinted/ttf/NotoSansSymbols2-Regular.ttf|c4a0a80f0041ce4be81e2478faad22776d23edb98ae3f0d19bd37044820ecf9d
NotoSansMath-Regular.ttf|$NOTO/NotoSansMath/hinted/ttf/NotoSansMath-Regular.ttf|d51afd5739c7ba6c44fcab35a88160e25dfb69a2d4ad0bd99533f8d894af1f96
NotoSansArmenian-Regular.ttf|$NOTO/NotoSansArmenian/hinted/ttf/NotoSansArmenian-Regular.ttf|720df88c332417a235b4d6209d14ec2e2bf4bfe2a954b7453d869ea593bfce1e
NotoSansGeorgian-Regular.ttf|$NOTO/NotoSansGeorgian/hinted/ttf/NotoSansGeorgian-Regular.ttf|d3e33254b09e7bb2c5cf0f17e554b80462056c5a107097f258d495168c3a9346
NotoSansThai-Regular.ttf|$NOTO/NotoSansThai/hinted/ttf/NotoSansThai-Regular.ttf|61cf814eec46b294d6ea4401ac295d0cecd5207bd2331dcc5a15e7301d30ee44
NotoEmoji-Regular.ttf|$GOOGLE/notoemoji/NotoEmoji%5Bwght%5D.ttf|de6c18832938afc99caf132b39d6a30a19bac7f2e812e28db2535b4608d27551
NotoSansCJK-Regular.ttc|$CJK/Sans/OTC/NotoSansCJK-Regular.ttc|b76b0433203017ca80401b2ee0dd69350349871c4b19d504c34dbdd80541690a
Noto-OFL.txt|$GOOGLE/notoemoji/OFL.txt|500bb1ccf43df7bbb522112f9133a52b16e1c35e809632f5d8609b179152de5b
"

mkdir -p "$OUT_DIR"
status=0
for line in $FONTS; do
  name="${line%%|*}"; rest="${line#*|}"; url="${rest%%|*}"; want="${rest#*|}"
  file="$OUT_DIR/$name"
  if [ ! -s "$file" ] || [ "${FONTS_FORCE:-0}" = "1" ]; then
    printf 'fetching %s\n' "$name"
    curl -fsSL -A curl --retry 3 "$url" -o "$file.part"
    mv "$file.part" "$file"
  fi
  have="$(sha256sum "$file" | cut -d' ' -f1)"
  if [ "$have" != "$want" ]; then
    printf '%s: SHA-256 is %s, expected %s\n' "$name" "$have" "$want" >&2
    status=2
  fi
done
[ "$status" = 0 ] || exit "$status"
printf 'fonts ready in %s (%s)\n' "$OUT_DIR" "$(du -sh "$OUT_DIR" | cut -f1)"
