#!/usr/bin/env bash
# Runs the disks-suite runner on Linux (WSL) against Linux's own read-only
# mounts of the test disk's partitions, to check the runner and its expected
# errors without booting InstantOS. Needs sudo -n (read-only loop devices,
# mounts) and gcc.
#
#   tools/disks-suite/host-check.sh [IMG]    (default build/disks-suite/disks.img)
#   HOST_RW=p8   mount that partition read-write instead (on a copy of the image!):
#                the self-test of the suite, which must then fail
#
# The partitions are attached as read-only loop devices (losetup -r), so the
# image cannot change; its checksums are compared before and after anyway.
# Linux gives EXDEV for the cross-mount rename/link and EBUSY for the mount
# points, both accepted by the runner; everything else must be EROFS as on
# InstantOS. Exits 0 only with fail=0.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
SUITE="$ROOT/tools/disks-suite"
IMG="${1:-$ROOT/build/disks-suite/disks.img}"
REGIONS="$IMG.regions"
[ -f "$IMG" ] && [ -f "$REGIONS" ] || { echo "host-check: build the disk first (make-disk.sh)" >&2; exit 2; }
MANIFEST="$(dirname "$IMG")/disks-manifest.txt"
[ -f "$MANIFEST" ] || { echo "host-check: missing $MANIFEST" >&2; exit 2; }
sudo -n true

TMP="$(mktemp -d "${TMPDIR:-/tmp}/disks-host.XXXXXX")"
FAKE="$TMP/root"; mkdir -p "$FAKE"
LOOPS=()
cleanup() {
  set +e
  if [ -d "$FAKE/XTDrives" ]; then
    for d in "$FAKE"/XTDrives/*; do mountpoint -q "$d" && sudo umount "$d"; done
    mountpoint -q "$FAKE/XTDrives" && sudo umount "$FAKE/XTDrives"
  fi
  mountpoint -q "$FAKE" && sudo umount "$FAKE"
  for l in "${LOOPS[@]}"; do sudo losetup -d "$l"; done
  rm -rf "$TMP"
}
trap cleanup EXIT

# The runner, its syscalls rerouted to host_shim.c: a copy of ostest.h whose
# syscall5 calls host_sc (the asm original renamed and unused).
mkdir -p "$TMP/src/os-testsuite" "$TMP/src/disks-suite"
sed 's/^static i64 syscall5(i64 n, i64 a, i64 b, i64 c, i64 d, i64 e){$/long host_sc(long,long,long,long,long,long);\nstatic i64 syscall5(i64 n, i64 a, i64 b, i64 c, i64 d, i64 e){ return host_sc(n,a,b,c,d,e); }\nstatic i64 syscall5_unused(i64 n, i64 a, i64 b, i64 c, i64 d, i64 e){/' \
  "$ROOT/tools/os-testsuite/ostest.h" > "$TMP/src/os-testsuite/ostest.h"
grep -q 'return host_sc' "$TMP/src/os-testsuite/ostest.h" || { echo "host-check: could not reroute syscall5" >&2; exit 2; }
cp "$SUITE/runner.c" "$SUITE/sha256.h" "$TMP/src/disks-suite/"
gcc -O1 -w -ffreestanding -fno-builtin -D_start=disks_main -c "$TMP/src/disks-suite/runner.c" -o "$TMP/runner.o"
gcc -O1 -c "$SUITE/host_shim.c" -o "$TMP/shim.o"
gcc -o "$TMP/disks-host" "$TMP/runner.o" "$TMP/shim.o"

before="$("$SUITE/make-disk.sh" --checksum "$IMG")"

sudo mount -t tmpfs -o size=64m tmpfs "$FAKE"
sudo mkdir -p "$FAKE/etc" "$FAKE/XTDrives"
sudo ln -s XTDrives "$FAKE/mnt"   # the old name (a kernel alias in InstantOS)
sudo cp "$MANIFEST" "$FAKE/disks-manifest.txt"
sudo mount -t tmpfs -o size=1m tmpfs "$FAKE/XTDrives"
mtab=""
n=0
while read -r name off len kind mnt rest; do
  case "$name" in ''|\#*|gpt-*) continue ;; esac
  case "$kind" in fat32|ext4|ntfs) ;; *) continue ;; esac
  n=$((n + 1))
  dir="$FAKE$mnt"; sudo mkdir -p "$dir"
  ro=-r; opt=ro; [ "${HOST_RW:-}" = "$name" ] && { ro=; opt=rw; }
  loop="$(sudo losetup $ro -f --show -o "$off" --sizelimit "$len" "$IMG")"; LOOPS+=("$loop")
  case "$kind" in
    fat32) sudo mount -t vfat -o $opt,utf8 "$loop" "$dir" ;;
    ext4)  sudo mount -t ext4 -o $opt$([ $opt = ro ] && echo ,noload) "$loop" "$dir" ;;
    ntfs)  sudo ntfs-3g -o $opt "$loop" "$dir" ;;
  esac
  mtab+="/dev/disk0$name $mnt $kind ro 0 0"$'\n'
done < "$REGIONS"
printf '/dev/disk0p2 / ext4 rw 0 0\n%s' "$mtab" | sudo tee "$FAKE/etc/mtab" >/dev/null
sudo mount -o remount,ro "$FAKE/XTDrives"

set +e
sudo DISKS_ROOT="$FAKE" "$TMP/disks-host" > "$TMP/out.log" 2>&1
rc=$?
set -e
cat "$TMP/out.log"
after="$("$SUITE/make-disk.sh" --checksum "$IMG")"
[ "$before" = "$after" ] && echo "host-check: image unchanged" || { echo "host-check: IMAGE CHANGED" >&2; rc=1; }
score="$(grep -a '\[disks\] SCORE' "$TMP/out.log" | tail -1)"
case "$score" in *" fail=0 "*) [ $rc = 0 ] && exit 0 ;; esac
exit 1
