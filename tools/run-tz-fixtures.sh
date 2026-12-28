#!/usr/bin/env bash
# mlibc's time zones (tz.hpp) on the build machine, under ASan/UBSan, against
# glibc, as tools/mlibc/instantos-time.patch has them: the image's zones (assets/zoneinfo) and all of the host's. Linux or WSL.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
(cd "$WORK" && git apply --include='options/ansi/include/mlibc/tz.hpp' "$ROOT/tools/mlibc/instantos-time.patch")
"${CXX:-g++}" -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all \
  -idirafter "$WORK/options/ansi/include" \
  "$ROOT/tools/tz-fixtures/tz_test.cpp" -o "$WORK/tz_test"
find "$ROOT/assets/zoneinfo" -type f -print0 | xargs -0 "$WORK/tz_test"
find /usr/share/zoneinfo -type f ! -path '*/right/*' ! -path '*/posix/*' -print0 | xargs -0 -n 80 -P "$(nproc)" "$WORK/tz_test"
