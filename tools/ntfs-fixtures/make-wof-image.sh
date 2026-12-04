#!/usr/bin/env bash
# A small NTFS image with WOF-compressed files, as CompactOS leaves them on
# Windows' C: (ntfs-3g cannot make them, so they are put together by hand):
# the unnamed stream a sparse placeholder of the file's size, the data in the
# "WofCompressedData" stream (made by Windows' own XPRESS compressor,
# make-vectors.ps1: build/ntfs-fixtures/vectors/wofmix.wof*), and a WOF
# reparse point naming the algorithm. lzx.bin claims LZX, which the driver
# does not read: it must fail rather than give wrong bytes.
#
#   tools/ntfs-fixtures/make-wof-image.sh   (WSL; sudo for ntfs-3g's mount)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="${OUT:-$ROOT/build/ntfs-fixtures}"
VEC="$OUT/vectors"
MNT="${MNT:-$HOME/ntfs-wof-mnt}"
IMG="$OUT/wof.img"
for f in wofmix.wofin wofmix.wof4096 wofmix.wof8192 wofmix.wof16384; do
  [ -f "$VEC/$f" ] || { echo "missing $VEC/$f (run make-vectors.ps1 on Windows)" >&2; exit 2; }
done
mountpoint -q "$MNT" 2>/dev/null && { echo "$MNT is in use" >&2; exit 2; }
mkdir -p "$MNT"
cleanup() { mountpoint -q "$MNT" 2>/dev/null && sudo umount "$MNT" || true; }
trap cleanup EXIT

rm -f "$IMG"
truncate -s 16M "$IMG"
mkntfs -F -q -Q -c 4096 -L "WOF" "$IMG" >/dev/null
sudo ntfs-3g -o streams_interface=xattr,uid=$(id -u),gid=$(id -g) "$IMG" "$MNT"
mkdir "$MNT/wof"
size=$(stat -c %s "$VEC/wofmix.wofin")
hex() { od -An -tx1 -v "$1" | tr -d ' \n'; }
# reparse buffer: tag 0x80000017, 16 bytes of data, then WOF_EXTERNAL_INFO
# {version 1, provider 2 = file} and FILE_PROVIDER_EXTERNAL_INFO_V1
# {version 1, algorithm}.
reparse() { printf '0x1700008010000000%s%s%s0%s000000' 01000000 02000000 01000000 "$1"; }
make() { # name stream algorithm
  local f="$MNT/wof/$1"
  truncate -s "$size" "$f"
  setfattr -n user.WofCompressedData -v "0x$(hex "$VEC/$2")" "$f"
  setfattr -h -n system.ntfs_reparse_data -v "$(reparse "$3")" "$f"
}
make x4k.bin wofmix.wof4096 0
make x8k.bin wofmix.wof8192 2
make x16k.bin wofmix.wof16384 3
make lzx.bin wofmix.wof4096 1
printf 'plain file next to them\n' > "$MNT/wof/plain.txt"
sync
sudo umount "$MNT"
trap - EXIT
echo "$IMG: $(du -h "$IMG" | cut -f1)"
