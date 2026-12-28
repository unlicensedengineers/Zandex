#!/usr/bin/env bash
# make-disk.sh OUT.img (Linux/WSL): check.py's root disk, with autorun.sh on it.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
w=$(mktemp -d); trap 'rm -rf "$w"' EXIT
mkdir -p "$w"/s/{root,tmp,usr,Apps,Users,config}
cp "$here/autorun.sh" "$w/s/"
truncate -s 128M "$w/d.img"
/sbin/mke2fs -q -F -b 4096 -L InstantOS \
  -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0,root_owner=0:0 -d "$w/s" "$w/d.img"
cp "$w/d.img" "$1"
