#!/usr/bin/env bash
# make-disk.sh OUT.img (Linux/WSL): check.py's root disk, an ext4 volume with
# maya's account to be made on the first boot and signed in by itself.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
w=$(mktemp -d); trap 'rm -rf "$w"' EXIT
mkdir -p "$w"/s/{root,tmp,usr,Apps,Users,config}
cp "$here/autorun.sh" "$here/u.sh" "$w/s/"
printf 'name=maya\ndisplay=Maya\npassword=Aster2026\nauto=1\n' > "$w/s/config/first-account"
chmod 600 "$w/s/config/first-account"
truncate -s 256M "$w/d.img"
/sbin/mke2fs -q -F -b 4096 -L InstantOS \
  -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0,root_owner=0:0 -d "$w/s" "$w/d.img"
cp "$w/d.img" "$1"
