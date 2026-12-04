#!/usr/bin/env bash
# The disks suite's test disk (tools/run-disks-suite.sh): one GPT image whose
# InstantOS partition is the root and whose other partitions the kernel must
# mount read-only under /XTDrives (or skip).
#
#   make-disk.sh [IMG]                 build IMG (default build/disks-suite/disks.img),
#                                      IMG.regions and build/disks-suite/disks-manifest.txt
#   make-disk.sh --checksum IMG [REGIONS]
#                                      sha256 of every region but the root (the
#                                      GPT areas and every other partition)
#   make-disk.sh --verify IMG [REGIONS]
#                                      sgdisk -v and a read-only fsck of each region
#
# Layout (sgdisk, 1 MiB aligned, 400 MiB disk):
#   p1  EF00  64 MiB  FAT32 "EFI TEST"   -> /XTDrives/EFI-TEST (no \EFI\BOOT\BOOTX64.EFI)
#   p2  9566fa50-...  96 MiB  ext4 "InstantOS" (restricted features): the root, /disks-manifest.txt
#   p3  8300  64 MiB  ext4 "Data Disk", mke2fs defaults (metadata_csum, 64bit, journal, htree)
#   p4  random type GUID, 8 MiB of random bytes   -> skipped (no file system)
#   p5  0C01  16 MiB  Microsoft reserved, zeros    -> skipped
#   p6  0700  96 MiB  NTFS "Win Data"              -> /XTDrives/Win-Data
#   p7  0700  32 MiB  NTFS without a label         -> /XTDrives/disk0p7
#   p8  0700  16 MiB  ext4 "Second", 1 KiB blocks, no journal -> /XTDrives/Second
#
# Needs (WSL Ubuntu): sgdisk, mtools, dosfstools, e2fsprogs, ntfs-3g (+ sudo -n
# for its FUSE mount), attr (setfattr), python3.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
SUITE_DIR="$ROOT/tools/disks-suite"
OUT_DIR="${OUT_DIR:-$ROOT/build/disks-suite}"
WORK_DIR="${WORK_DIR:-$ROOT/build/disks-work/suite}"
MiB=1048576
export MTOOLS_SKIP_CHECK=1

INSTANTOS_GUID=9566FA50-7665-4F44-962E-113FD99CDC87
UNKNOWN_GUID=6A1D4F9E-2C7B-4E55-9A3D-8B0C7E2F1D44

die() { echo "make-disk: $*" >&2; exit 1; }

# ---------------------------------------------------------------- --checksum
region_sum() { # IMG OFFSET LENGTH
  dd if="$1" bs=1M iflag=skip_bytes,count_bytes skip="$2" count="$3" status=none | sha256sum | cut -d' ' -f1
}

checksum_mode() {
  local img="$1" regions="${2:-$1.regions}"
  [ -f "$img" ] || die "no image $img"
  [ -f "$regions" ] || die "no regions file $regions"
  local name off len kind rest
  while read -r name off len kind rest; do
    case "$name" in ''|\#*) continue ;; esac
    [ "$kind" = root ] && continue
    printf '%s %s %s %s\n' "$name" "$off" "$len" "$(region_sum "$img" "$off" "$len")"
  done < "$regions"
}

# ---------------------------------------------------------------- --verify
verify_mode() {
  local img="$1" regions="${2:-$1.regions}"
  [ -f "$img" ] || die "no image $img"
  [ -f "$regions" ] || die "no regions file $regions"
  local tmp; tmp="$(mktemp -d "${TMPDIR:-/tmp}/disks-verify.XXXXXX")"
  local status=0 name off len kind rest
  echo "== sgdisk -v"; sgdisk -v "$img" || status=1
  echo "== sgdisk -p"; sgdisk -p "$img" || status=1
  while read -r name off len kind rest; do
    case "$name" in ''|\#*|gpt-*) continue ;; esac
    local part="$tmp/$name.img"
    dd if="$img" of="$part" bs=1M iflag=skip_bytes,count_bytes skip="$off" count="$len" status=none
    echo "== $name ($kind ${rest:-}) at $off, $((len / MiB)) MiB"
    case "$kind" in
      fat32)
        fsck.vfat -n "$part" || status=1
        echo "label: $(fatlabel "$part" 2>/dev/null)" ;;
      ext4|root)
        e2fsck -fn "$part" || status=1
        dumpe2fs -h "$part" 2>/dev/null | grep -E '^(Filesystem volume name|Filesystem features|Block size):' ;;
      ntfs)
        ntfsfix -n "$part" || status=1
        echo "label: '$(ntfslabel -f "$part" 2>/dev/null)'" ;;
      zero)
        if cmp -s -n "$len" "$part" /dev/zero; then echo "all zeros"; else echo "NOT zero"; status=1; fi ;;
      random)
        if blkid -p "$part" >/dev/null 2>&1; then echo "blkid recognises it:"; blkid -p "$part"; status=1
        else echo "no file system signature (blkid)"; fi ;;
    esac
    rm -f "$part"
  done < "$regions"
  rm -rf "$tmp"
  return $status
}

case "${1:-}" in
  --checksum) shift; checksum_mode "$@"; exit 0 ;;
  --verify)   shift; verify_mode "$@"; exit $? ;;
  -h|--help)  sed -n '2,25p' "$0"; exit 0 ;;
esac

# ---------------------------------------------------------------- build
IMG="${1:-$OUT_DIR/disks.img}"
REGIONS="$IMG.regions"
MANIFEST="$OUT_DIR/disks-manifest.txt"
mkdir -p "$OUT_DIR" "$WORK_DIR"
for t in sgdisk mformat mcopy mkfs.vfat mke2fs debugfs mkntfs ntfs-3g setfattr getfattr python3; do
  command -v "$t" >/dev/null || die "missing $t"
done
sudo -n true 2>/dev/null || die "sudo -n is needed for the ntfs-3g mounts"

# Source trees and the FUSE mount point live on the Linux side (symlinks and
# FUSE need a real file system; /mnt/d is drvfs); file system images in WORK_DIR.
TMP="$(mktemp -d "${TMPDIR:-/tmp}/disks-suite.XXXXXX")"
MNT="$TMP/mnt"; mkdir -p "$MNT"
SRC="$TMP/src"; RB="$TMP/readback"
cleanup() {
  if mountpoint -q "$MNT" 2>/dev/null; then sudo umount "$MNT" || sudo umount -l "$MNT" || true; fi
  rm -rf "$TMP"
}
trap cleanup EXIT

# Deterministic pseudo-random bytes: rnd SEED BYTES > file
rnd() { python3 -I -c 'import random,sys; sys.stdout.buffer.write(random.Random(sys.argv[1]).randbytes(int(sys.argv[2])))' "$1" "$2"; }
# Compressible text: txt SEED BYTES > file
txt() { python3 -I -c '
import random,sys
r=random.Random(sys.argv[1]); n=int(sys.argv[2]); w=["alpha","beta","gamma","delta","kernel","disk","mount","read","only","NTFS","cluster","record"]
out=bytearray(); i=0
while len(out)<n:
    out+=(("%06d " % i)+" ".join(r.choice(w) for _ in range(9))+"\n").encode(); i+=1
sys.stdout.buffer.write(bytes(out[:n]))' "$1" "$2"; }

# ---- partition table
rm -f "$IMG" "$REGIONS"
truncate -s 400M "$IMG"
sgdisk -o \
  -n 1:2048:+64M -t 1:EF00 -c 1:"EFI system partition" \
  -n 2:0:+96M -t 2:$INSTANTOS_GUID -c 2:"InstantOS" \
  -n 3:0:+64M -t 3:8300 -c 3:"linux-data-part" \
  -n 4:0:+8M  -t 4:$UNKNOWN_GUID -c 4:"unknown-random" \
  -n 5:0:+16M -t 5:0C01 -c 5:"Microsoft reserved partition" \
  -n 6:0:+96M -t 6:0700 -c 6:"Basic data partition" \
  -n 7:0:+32M -t 7:0700 -c 7:"Basic data partition" \
  -n 8:0:+16M -t 8:0700 -c 8:"Basic data partition" \
  "$IMG" >/dev/null

first_sector() { sgdisk -i "$1" "$IMG" | awk '/^First sector:/{print $3}'; }
last_sector()  { sgdisk -i "$1" "$IMG" | awk '/^Last sector:/{print $3}'; }
declare -A OFF LEN
for n in 1 2 3 4 5 6 7 8; do
  f="$(first_sector $n)"; l="$(last_sector $n)"
  OFF[$n]=$((f * 512)); LEN[$n]=$(((l - f + 1) * 512))
done
DISK_BYTES="$(stat -c %s "$IMG")"

place() { # PART IMAGEFILE: copy a file system image to its partition
  local n="$1" src="$2"
  [ "$(stat -c %s "$src")" -le "${LEN[$n]}" ] || die "p$n image larger than the partition"
  dd if="$src" of="$IMG" bs=1M seek=$((OFF[$n] / MiB)) conv=notrunc,sparse status=none
}
fsimg() { # PART NAME -> path of a zeroed image file of the partition's size
  local f="$WORK_DIR/$2.img"; rm -f "$f"; truncate -s "${LEN[$1]}" "$f"; echo "$f"
}

# ---- p1: FAT32 EFI system partition (ASCII names only: the driver's LFN
# reader keeps the low byte of each UTF-16 unit)
S="$SRC/fat"; mkdir -p "$S/EFI/Vendor/nested/deeper" "$S/EFI/Vendor/nested/empty" "$S/Many"
printf 'timeout=5\ndefault=instantos\n# disks suite\n' > "$S/EFI/Vendor/config.txt"
txt fat-leaf 5000 > "$S/EFI/Vendor/nested/deeper/Leaf file.txt"
rnd fat-big 1048576 > "$S/Big1M.bin"
txt fat-spaces 777 > "$S/A long file name with spaces.txt"
txt fat-lfn 3000 > "$S/This is a deliberately long file name spanning several LFN entries.txt"
rnd fat-odd 100003 > "$S/Odd-Size.bin"
: > "$S/Empty.txt"
printf 'short upper-case 8.3 name\n' > "$S/README.TXT"
for i in $(seq -w 1 100); do printf 'FAT entry %s\n' "$i" > "$S/Many/file number $i with a long name.txt"; done
FAT="$(fsimg 1 p1-fat32)"
mkfs.vfat -F 32 -s 1 -S 512 -n "EFI TEST" -h "$((OFF[1] / 512))" "$FAT" >/dev/null
mcopy -s -i "$FAT" "$S"/* ::/
mkdir -p "$RB/fat"; mcopy -s -n -i "$FAT" "::/*" "$RB/fat/"
diff -r "$S" "$RB/fat" || die "FAT read-back differs from its source"
mdir -/ -i "$FAT" ::/EFI | grep -qi 'BOOT' && die "the ESP must not have \\EFI\\BOOT"
place 1 "$FAT"

# ---- p3: ext4 "Data Disk", mke2fs defaults
S="$SRC/data"; mkdir -p "$S/tree/a/b/c" "$S/Many" "$S/emptydir"
txt data-deep 9000 > "$S/tree/a/b/c/deep.txt"
printf '# Data Disk\nA Linux ext4 partition the kernel must mount read-only.\n' > "$S/tree/readme.md"
rnd data-big 2097152 > "$S/tree/big2m.bin"
rnd data-odd 12345 > "$S/odd-12345.bin"
txt data-70k 70000 > "$S/tree/a/seventy-k.txt"
: > "$S/empty.txt"
printf 'ext4 UTF-8 name\n' > "$S/ünïcödé.txt"
ln -s tree/big2m.bin "$S/link-to-big"
ln -s "tree/a/b/c/../../../tree/a/b/c/../../../tree/a/b/c/deep.txt" "$S/long-link"   # > 60 bytes: a block symlink
for i in $(seq -w 0 999); do printf 'ext4 entry %s\n' "$i" > "$S/Many/entry-$i.txt"; done
DATA="$(fsimg 3 p3-ext4)"
mke2fs -q -F -t ext4 -L "Data Disk" -d "$S" "$DATA"
mkdir -p "$RB/data"; debugfs -R "rdump / $RB/data" "$DATA" >/dev/null 2>&1
rmdir "$RB/data/lost+found" 2>/dev/null || true
diff -r --no-dereference "$S" "$RB/data" || die "ext4 Data Disk read-back differs"
place 3 "$DATA"

# ---- p4: unknown type, random bytes
rnd p4-random "${LEN[4]}" > "$WORK_DIR/p4-random.img"; place 4 "$WORK_DIR/p4-random.img"
# ---- p5: Microsoft reserved, zeros (the fresh image already is)

# ---- p6: NTFS "Win Data"
S="$SRC/ntfs"; mkdir -p "$S/Documents/Projects/alpha" "$S/Documents/Projects/beta" "$S/Many" \
  "$S/compressed/sub" "$S/dosnames" "$S/emptydir" "$S/Ünïcödé dir"
txt ntfs-report 20000 > "$S/Documents/report.txt"
ln "$S/Documents/report.txt" "$S/Documents/report-hardlink.txt"
txt ntfs-notes 1500 > "$S/Documents/Projects/alpha/notes.md"
rnd ntfs-beta 70001 > "$S/Documents/Projects/beta/data.bin"
printf 'NTFS: 日本語のファイル名\n' > "$S/日本語.txt"
printf 'NTFS: an emoji (a UTF-16 surrogate pair)\n' > "$S/😀.txt"
printf 'n tilde\n' > "$S/Ünïcödé dir/ñ.txt"
printf 'mixed case\n' > "$S/Mixed Case Name.TXT"
printf 'resident\n' > "$S/tiny.txt"                       # data inside the MFT record
: > "$S/empty.txt"
rnd ntfs-big 3145728 > "$S/big3m.bin"
txt ntfs-odd 123457 > "$S/odd-123457.txt"
LONG="$(printf 'A very long NTFS file name %.0s' 1 2 3 4)"; printf 'long name\n' > "$S/${LONG}end.txt"
for i in $(seq -w 0 999); do printf 'NTFS item %s\n' "$i" > "$S/Many/item-$i.txt"; done
txt ntfs-ctext 300000 > "$S/compressed/text.txt"           # several 64 KiB compression units
rnd ntfs-crand 200000 > "$S/compressed/random.bin"         # incompressible units stored raw
{ txt ntfs-cmix 100000; rnd ntfs-cmix 100000; txt ntfs-cmix2 65536; } > "$S/compressed/mixed.bin"
printf 'small compressed file\n' > "$S/compressed/small.txt"
txt ntfs-cinner 40000 > "$S/compressed/sub/inner.txt"
truncate -s 4194304 "$S/sparse.bin"                         # holes between three extents
rnd ntfs-sp1 65536 | dd of="$S/sparse.bin" conv=notrunc status=none
rnd ntfs-sp2 100000 | dd of="$S/sparse.bin" bs=1 seek=2097152 conv=notrunc status=none
printf 'sparse tail' | dd of="$S/sparse.bin" bs=1 seek=$((4194304 - 11)) conv=notrunc status=none
printf 'one\n' > "$S/dosnames/Long file name one.txt"
printf 'two\n' > "$S/dosnames/Another long name two.txt"
NTFS="$(fsimg 6 p6-ntfs)"
mkntfs -q -F -Q -L "Win Data" -p "$((OFF[6] / 512))" -H 255 -S 63 "$NTFS" 2>/dev/null
sudo ntfs-3g -o compression "$NTFS" "$MNT"
sudo mkdir "$MNT/compressed"
sudo setfattr -h -v 0x00000800 -n system.ntfs_attrib_be "$MNT/compressed"
sudo cp -r --preserve=links --sparse=always "$S/." "$MNT/"
# Windows gives long names a second, DOS (8.3) name; ntfs-3g makes none itself.
sudo setfattr -h -n system.ntfs_dos_name -v "LONGFI~1.TXT" "$MNT/dosnames/Long file name one.txt"
sudo setfattr -h -n system.ntfs_dos_name -v "ANOTHE~1.TXT" "$MNT/dosnames/Another long name two.txt"
ntattr() { # PATH -> the NTFS attribute word (FILE_ATTRIBUTE_*) as 0x........
  local v; v="$(sudo getfattr -h -e hex -n system.ntfs_attrib_be "$MNT/$1" 2>/dev/null | sed -n 's/^system.ntfs_attrib_be=//p')"
  [ -n "$v" ] || die "no NTFS attributes for $1"; echo "$v"
}
for f in compressed/text.txt compressed/random.bin compressed/mixed.bin compressed/sub/inner.txt; do
  a="$(ntattr "$f")"; [ $((a & 0x800)) -ne 0 ] || die "NTFS $f is not compressed ($a)"
done
a="$(ntattr sparse.bin)"; [ $((a & 0x200)) -ne 0 ] || die "NTFS sparse.bin is not sparse ($a)"
[ "$(sudo stat -c %h "$MNT/Documents/report.txt")" = 2 ] || die "NTFS hard link missing"
sudo getfattr -h -n system.ntfs_dos_name "$MNT/dosnames/Long file name one.txt" 2>/dev/null | grep -q 'LONGFI~1.TXT' \
  || die "NTFS DOS name missing"
sudo umount "$MNT"
ntfsfix -n "$NTFS" >/dev/null || die "ntfsfix -n failed on p6"
sudo ntfs-3g -o ro "$NTFS" "$MNT"
sudo diff -r "$S" "$MNT" || die "NTFS Win Data read-back differs"
sudo python3 -I "$SUITE_DIR/manifest.py" --mount /XTDrives/Win-Data --fs ntfs "$MNT" > "$WORK_DIR/p6.manifest"
sudo umount "$MNT"
place 6 "$NTFS"

# ---- p7: NTFS without a label
S="$SRC/ntfs7"; mkdir -p "$S/dir"
printf 'unlabelled NTFS volume\n' > "$S/a.txt"
rnd ntfs7-b 102400 > "$S/dir/b.bin"
NTFS7="$(fsimg 7 p7-ntfs)"
mkntfs -q -F -Q -p "$((OFF[7] / 512))" -H 255 -S 63 "$NTFS7" 2>/dev/null
sudo ntfs-3g "$NTFS7" "$MNT"; sudo cp -r "$S/." "$MNT/"; sudo umount "$MNT"
ntfsfix -n "$NTFS7" >/dev/null || die "ntfsfix -n failed on p7"
sudo ntfs-3g -o ro "$NTFS7" "$MNT"
sudo diff -r "$S" "$MNT" || die "NTFS p7 read-back differs"
sudo python3 -I "$SUITE_DIR/manifest.py" --mount /XTDrives/disk0p7 --fs ntfs "$MNT" > "$WORK_DIR/p7.manifest"
sudo umount "$MNT"
place 7 "$NTFS7"

# ---- p8: ext4 "Second" on a basic-data partition, 1 KiB blocks, no journal
S="$SRC/second"; mkdir -p "$S/sub" "$S/emptydir"
printf 'second ext4 volume\n' > "$S/hello.txt"
rnd second-data 307200 > "$S/sub/data.bin"
SECOND="$(fsimg 8 p8-ext4)"
mke2fs -q -F -t ext4 -b 1024 -O ^has_journal -L Second -d "$S" "$SECOND"
mkdir -p "$RB/second"; debugfs -R "rdump / $RB/second" "$SECOND" >/dev/null 2>&1
rmdir "$RB/second/lost+found" 2>/dev/null || true
diff -r --no-dereference "$S" "$RB/second" || die "ext4 Second read-back differs"
place 8 "$SECOND"

# ---- the manifest, then p2 (the root) holding it
M="$WORK_DIR/disks-manifest.txt"
{
  printf '# InstantOS disks suite manifest (tools/disks-suite/make-disk.sh)\n'
  printf '# M dir fstype | D path count(-1: unchecked) | path size sha256 | L path target | X path\n'
  python3 -I "$SUITE_DIR/manifest.py" --mount /XTDrives/EFI-TEST --fs fat32 "$RB/fat"
  python3 -I "$SUITE_DIR/manifest.py" --mount /XTDrives/Data-Disk --fs ext4 --extra-dir lost+found "$SRC/data"
  cat "$WORK_DIR/p6.manifest" "$WORK_DIR/p7.manifest"
  python3 -I "$SUITE_DIR/manifest.py" --mount /XTDrives/Second --fs ext4 --extra-dir lost+found "$SRC/second"
  # Names that must not exist: the root, the skipped partitions, the labelled
  # partitions under their numbers, and labels with their spaces kept.
  for x in disk0p1 disk0p2 disk0p3 disk0p4 disk0p5 disk0p6 disk0p8 InstantOS \
           "EFI TEST" "Data Disk" "Win Data" EFI_TEST Data_Disk Win_Data; do
    printf 'X\t/XTDrives/%s\n' "$x"
  done
} > "$M"
cp "$M" "$MANIFEST"
S="$SRC/root"; mkdir -p "$S"; cp "$M" "$S/disks-manifest.txt"
ROOTFS="$(fsimg 2 p2-root)"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0 -L InstantOS -d "$S" "$ROOTFS"
place 2 "$ROOTFS"

# ---- regions: what --checksum covers (all but the root)
{
  echo "# name offset length kind label/expected mount"
  echo "gpt-head 0 $MiB gpt"
  echo "p1 ${OFF[1]} ${LEN[1]} fat32 /XTDrives/EFI-TEST"
  echo "p2 ${OFF[2]} ${LEN[2]} root /"
  echo "p3 ${OFF[3]} ${LEN[3]} ext4 /XTDrives/Data-Disk"
  echo "p4 ${OFF[4]} ${LEN[4]} random skipped"
  echo "p5 ${OFF[5]} ${LEN[5]} zero skipped(msr)"
  echo "p6 ${OFF[6]} ${LEN[6]} ntfs /XTDrives/Win-Data"
  echo "p7 ${OFF[7]} ${LEN[7]} ntfs /XTDrives/disk0p7"
  echo "p8 ${OFF[8]} ${LEN[8]} ext4 /XTDrives/Second"
  echo "gpt-tail $((DISK_BYTES - MiB)) $MiB gpt"
} > "$REGIONS"
rm -f "$WORK_DIR"/p*.img

verify_mode "$IMG" "$REGIONS" > "$WORK_DIR/verify.log" 2>&1 || { cat "$WORK_DIR/verify.log"; die "verification failed"; }

files="$(grep -c $'^/' "$M" || true)"
echo "DISKS_IMG=$IMG"
echo "DISKS_REGIONS=$REGIONS"
echo "DISKS_MANIFEST=$MANIFEST"
printf 'manifest: %s mounts, %s dirs, %s files, %s links, %s absent\n' \
  "$(grep -c $'^M\t' "$M")" "$(grep -c $'^D\t' "$M")" "$files" "$(grep -c $'^L\t' "$M")" "$(grep -c $'^X\t' "$M")"
