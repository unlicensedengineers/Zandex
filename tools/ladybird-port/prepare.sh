#!/bin/bash
# Prepares what the Ladybird port's builds need besides the tree: the compiler
# link, an empty libatomic (x86-64 has no need for one) and the overlay ports,
# which are copies of vcpkg's with a small change (tools/ladybird-port/overlays).
#
#   prepare.sh VCPKG_CHECKOUT OVERLAY_OUT
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../.." && pwd)"
: "${MLIBC_ROOT:=$tree/build/mlibc-root}"
vcpkg="$1"; out="$2"

ln -sf instantos-cc "$here/instantos-c++"
if [ ! -e "$MLIBC_ROOT/lib/libatomic.a" ]; then
  printf '/* compiler-rt and inline code do it all on x86-64 */\n' > /tmp/empty.c
  "$here/instantos-cc" -c /tmp/empty.c -o /tmp/empty.o
  /usr/lib/llvm-20/bin/llvm-ar rcs "$MLIBC_ROOT/lib/libatomic.a" /tmp/empty.o
fi

mkdir -p "$out"
# vcpkg's meson tool of the version Ladybird pins, told that x64-instantos is a
# cross build: its own test is the CPU, which is the same.
version="$(python3 - "$vcpkg" <<'PY'
import json, sys
d = json.load(open(sys.argv[1] + "/versions/v-/vcpkg-tool-meson.json"))
for v in d["versions"]:
    if v.get("version") == "1.9.0" and v.get("port-version") == 10:
        print(v["git-tree"])
PY
)"
[ -n "$version" ] || { echo "prepare.sh: vcpkg-tool-meson 1.9.0#10 not found" >&2; exit 1; }
rm -rf "$out/vcpkg-tool-meson"
mkdir -p "$out/vcpkg-tool-meson"
git -C "$vcpkg" archive "$version" | tar -xf - -C "$out/vcpkg-tool-meson"
python3 - "$out/vcpkg-tool-meson" <<'PY'
import re, sys
d = sys.argv[1]
p = d + "/vcpkg_configure_meson.cmake"
s = open(p).read()
old = "    z_vcpkg_get_build_and_host_system(MESON_HOST_MACHINE MESON_BUILD_MACHINE IS_CROSS)\n"
assert s.count(old) == 1, "the call to patch"
s = s.replace(old, old + '    if(TARGET_TRIPLET STREQUAL "x64-instantos")\n        set(IS_CROSS TRUE)   # InstantOS programs do not run here\n    endif()\n')
open(p, "w").write(s)
p = d + "/meson.template.in"
s = open(p).read()
old = "[properties]\n"
assert s.count(old) == 1
s = s.replace(old, old + "needs_exe_wrapper = @MESON_NEEDS_EXE_WRAPPER@\n")
open(p, "w").write(s)
p = d + "/vcpkg_configure_meson.cmake"
s = open(p).read()
old = '        set(IS_CROSS TRUE)   # InstantOS programs do not run here\n'
assert s.count(old) == 1
s = s.replace(old, old + '        set(MESON_NEEDS_EXE_WRAPPER true)\n')
s = s.replace('    if(TARGET_TRIPLET STREQUAL "x64-instantos")\n', '    set(MESON_NEEDS_EXE_WRAPPER false)\n    if(TARGET_TRIPLET STREQUAL "x64-instantos")\n')
open(p, "w").write(s)
PY
# Ladybird's manifest pins the meson tool; the overlay port replaces it.
echo "prepared: $out"
