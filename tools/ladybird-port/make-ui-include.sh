#!/bin/bash
# The UI library's headers for a build on mlibc and libc++ (as the compositor's,
# tools/build-compositor-mlibc.sh): ilibcxx's own headers, with its stand-ins for
# the standard ones replaced (graphics-compositor/mlibc/shim).
#
#   make-ui-include.sh OUT_DIR
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../.." && pwd)"
ilibcxx="$tree/outside/iUserApps/outside/ilibcxx"
out="$1"
new="$out.new"
rm -rf "$new"; mkdir -p "$new/ui"
cp "$tree/outside/iUserApps/graphics-compositor/mlibc/shim/"*.hpp "$new/"
printf '#pragma once\n#include <memory>\n#include <cstdlib>\n' > "$new/memory.hpp"
for header in resizer.hpp anti_aliasing.hpp service_protocol.hpp svg_renderer.hpp time.hpp stb_image.h stb_truetype.h; do
  cp "$ilibcxx/include/$header" "$new/"
done
# mlibc's <sys/stat.h> makes st_atime and the others macros, which would rewrite
# the fields of the kernel's Stat.
cp "$ilibcxx/include/syscall.hpp" "$new/syscall_ilibcxx.hpp"
{
  echo '#pragma once'
  for m in st_atime st_mtime st_ctime; do echo "#pragma push_macro(\"$m\")"; echo "#undef $m"; done
  echo '#include "syscall_ilibcxx.hpp"'
  for m in st_atime st_mtime st_ctime; do echo "#pragma pop_macro(\"$m\")"; done
} > "$new/syscall.hpp"
cp "$ilibcxx/include/ui/"*.hpp "$new/ui/"
mkdir -p "$new/instantos"
cp "$ilibcxx/include/instantos/paths.h" "$new/instantos/"   # where the assets are (plans/layout.md)
# Only what changed, so that nothing is compiled again for nothing.
mkdir -p "$out/ui" "$out/instantos"
(cd "$new" && find . -type f) | while read -r f; do
  cmp -s "$new/$f" "$out/$f" || cp "$new/$f" "$out/$f"
done
rm -rf "$new"
