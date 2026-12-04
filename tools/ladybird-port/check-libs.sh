#!/bin/bash
# What a directory of shared libraries (the port's dependencies) needs from
# outside: the libraries named by NEEDED that neither it nor mlibc's sysroot
# has, and the symbols left undefined that none of them defines.
#
#   check-libs.sh LIB_DIR
set -u
here="$(cd "$(dirname "$0")" && pwd)"
: "${MLIBC_ROOT:=$(cd "$here/../.." && pwd)/build/mlibc-root}"
NM=/usr/lib/llvm-20/bin/llvm-nm; RE=/usr/lib/llvm-20/bin/llvm-readelf
dir="$1"
libs=$(find "$dir" -maxdepth 1 -name '*.so*' -type f)
echo "libraries: $(echo "$libs" | wc -l)"

# Where a soname can come from.
have=$(mktemp); trap 'rm -f "$have" "$def" "$und"' EXIT
for f in $libs "$MLIBC_ROOT"/lib/*.so*; do
  basename "$f"
  $RE -d "$f" 2>/dev/null | sed -n 's/.*SONAME.*\[\(.*\)\].*/\1/p'
done | sort -u > "$have"
echo "-- NEEDED with no library for it:"
for f in $libs; do
  $RE -d "$f" 2>/dev/null | sed -n 's/.*NEEDED.*\[\(.*\)\].*/\1/p' | while read -r n; do
    grep -qxF "$n" "$have" || echo "$(basename "$f") needs $n"
  done
done | sort -u

def=$(mktemp); und=$(mktemp)
for f in $libs "$MLIBC_ROOT"/lib/*.so "$MLIBC_ROOT"/lib/*.so.*; do
  $NM -D --defined-only "$f" 2>/dev/null | awk '{print $NF}' | sed 's/@.*//'
done | sort -u > "$def"
echo "-- undefined and defined by none:"
for f in $libs; do
  $NM -D --undefined-only "$f" 2>/dev/null | awk '$1 == "U" {print $2}' | sed 's/@.*//' | sort -u | comm -23 - "$def" | while read -r s; do
    echo "$s <- $(basename "$f")"
  done
done | sort | awk '{n[$1]++; by[$1]=$3} END {for (s in n) print s, "(" n[s] " libs, " by[s] ")"}' | sort
