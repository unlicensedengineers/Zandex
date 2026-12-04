#!/usr/bin/env bash
# The installer onto another system's partition, with its boot files and the
# firmware's boot entry, in QEMU (OVMF; QEMU_WIN=1 for WHPX from WSL):
#   1. live boot (iboot.cfg root=none): /bin/login is driver.c built with
#      INSTALL_ANYWHERE, which runs instant-install --yes --erase-other
#      --boot-first --progress disk0p3 (partition 3: basic data holding ext4
#      labelled "Linux", another system's)
#   2. on the host: partition 3 has the InstantOS type and a clean ext4; the
#      ESP has \EFI\InstantOS\iboot.efi, kernel.efi and initrd, and still its
#      other files; partition 2 is untouched
#   3. \EFI\BOOT\INSTANTOS.EFI and INITRD are taken off the ESP and iboot.cfg
#      still says root=none: only the boot entry (first in BootOrder, its load
#      options naming the root, kernel and INITRD) can start the installed
#      system, with the firmware's variables kept from boot 1 (KEEP_VARS)
# Exit 0 only if all pass. OUT_DIR (default build/anywhere-test).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
OUT_DIR="${OUT_DIR:-$BUILD_DIR/anywhere-test}"
CC="${CC:-clang}"
LD="${LD:-ld.lld}"

if [ "${SKIP_BUILD:-0}" != "1" ]; then
  cmake --build "$BUILD_DIR" --target iso --parallel "$(nproc)" >/dev/null
fi
ENTRY_LIST="$BUILD_DIR/initrd-entries.txt"
grep -q "^bin/instant-install:" "$ENTRY_LIST" && grep -q "^bin/mke2fs:" "$ENTRY_LIST" \
  && grep -q "^System/Boot/kernel.efi:" "$ENTRY_LIST" || {
  echo "anywhere-test: instant-install, mke2fs or /System/Boot missing from the image (rerun cmake)" >&2
  exit 2
}
rm -rf "$OUT_DIR"; mkdir -p "$OUT_DIR"

"$CC" --target=x86_64-unknown-elf -ffreestanding -fPIE -fno-stack-protector -nostdinc -O1 -DINSTALL_ANYWHERE \
  -c "$ROOT/tools/install-test/driver.c" -o "$OUT_DIR/driver.o"
"$LD" --gc-sections --build-id=none --hash-style=sysv -z max-page-size=0x1000 \
  -pie -e _start --dynamic-linker /lib/ld-instantos.so -o "$OUT_DIR/driver" "$OUT_DIR/driver.o"
ENTRIES=()
while IFS= read -r entry; do
  case "$entry" in ""|bin/login:*) ;; *) ENTRIES+=("$entry") ;; esac
done < "$ENTRY_LIST"
ENTRIES+=("bin/login:$OUT_DIR/driver")
"$BUILD_DIR/mkInitrd_build/mkInitrd" "$OUT_DIR/initrd.img" "${ENTRIES[@]}" >/dev/null

printf '# InstantOS boot settings: the live system\nroot=none\n' > "$OUT_DIR/iboot.cfg"
SKIP_BUILD=1 OUT_DIR="$OUT_DIR" INITRD_FILE="$OUT_DIR/initrd.img" \
  "$ROOT/tools/boot/make-boot-disk.sh" > "$OUT_DIR/make.out"
DISK="$OUT_DIR/disk.img"
ESP_OFF=$((2048 * 512))
offset() {   # <n> -> partition n's byte offset
  sfdisk -d "$DISK" | awk -v n="$1" '/ : start=/ {i++; if (i == n) {gsub(/[ ,=]+/, " "); for (k = 1; k <= NF; k++) if ($k == "start") print $(k + 1) * 512}}'
}
P2_OFF=$(offset 2)
P3_OFF=$(offset 3)
P3_SIZE_MB=$(( ( $(sfdisk -d "$DISK" | awk '/ : start=/ {i++; if (i == 3) {gsub(/[ ,=]+/, " "); for (k = 1; k <= NF; k++) if ($k == "size") print $(k + 1)}}') * 512) / 1048576 ))
# Partition 3 becomes another system's: ext4 labelled "Linux" with a file.
mke2fs -q -F -t ext4 -L Linux -E offset="$P3_OFF" "$DISK" "${P3_SIZE_MB}M"
echo "someone else's" > "$OUT_DIR/theirs.txt"
debugfs -w -R "write $OUT_DIR/theirs.txt /theirs.txt" "$DISK?offset=$P3_OFF" >/dev/null 2>&1
dd if="$DISK" bs=1M skip=$((P2_OFF / 1048576)) count=64 status=none | sha256sum > "$OUT_DIR/p2.sha"
ESP="$DISK@@$ESP_OFF"
mdir -i "$ESP" ::/EFI/BOOT > "$OUT_DIR/esp-before.txt"

fail=0
echo "== 1. live boot, install onto another system's partition"
KEEP=1 LOG="$OUT_DIR/boot1.log" OUT_DIR="$OUT_DIR" \
  "$ROOT/tools/boot/run-boot-disk.sh" 'installtest\] INSTALL_FAILED' 1800 || true
grep -a "\[storage\] partitions\|\[installtest\]\|instant-install\|^\[[1-6]/6\]\|^      \|^@step\|^@fail\|^@done\|Done\.\|\[efi\]\|\[mount\]" "$OUT_DIR/boot1.log" | head -40
grep -aq "INSTALL_OK" "$OUT_DIR/boot1.log" || { echo "anywhere-test: FAIL the install"; fail=1; }
grep -aq "^@done" "$OUT_DIR/boot1.log" || { echo "anywhere-test: FAIL no @done progress line"; fail=1; }
grep -aq "^@step 5 6 Adding InstantOS to the boot menu" "$OUT_DIR/boot1.log" || { echo "anywhere-test: FAIL no boot menu step"; fail=1; }
sleep 3

echo "== 2. the disk, from the host"
TYPE=$(sfdisk --part-type "$DISK" 3)
[ "${TYPE,,}" = "9566fa50-7665-4f44-962e-113fd99cdc87" ] && echo "ok: partition 3 has the InstantOS type" \
  || { echo "anywhere-test: FAIL partition 3's type is $TYPE"; fail=1; }
dd if="$DISK" of="$OUT_DIR/p3.img" bs=1M skip=$((P3_OFF / 1048576)) status=none
e2fsck -fn "$OUT_DIR/p3.img" > "$OUT_DIR/e2fsck.out" 2>&1 && echo "ok: e2fsck clean" \
  || { echo "anywhere-test: FAIL e2fsck"; tail -20 "$OUT_DIR/e2fsck.out"; fail=1; }
debugfs -R "stat /.installed" "$OUT_DIR/p3.img" 2>/dev/null | grep -q "Inode:" && echo "ok: /.installed" \
  || { echo "anywhere-test: FAIL no /.installed"; fail=1; }
debugfs -R "stat /theirs.txt" "$OUT_DIR/p3.img" 2>/dev/null | grep -q "Inode:" && { echo "anywhere-test: FAIL the old file system is still there"; fail=1; }
rm -f "$OUT_DIR/p3.img"
mdir -i "$ESP" ::/EFI/InstantOS | tee "$OUT_DIR/esp-instantos.txt"
for f in iboot.efi kernel.efi initrd; do
  case "$f" in iboot.efi) src="$BUILD_DIR/BOOTX64.EFI" ;; kernel.efi) src="$BUILD_DIR/INSTANTOS.EFI" ;; initrd) src="$BUILD_DIR/boot-initrd.img" ;; esac
  mcopy -o -i "$ESP" "::/EFI/InstantOS/$f" "$OUT_DIR/got-$f" 2>/dev/null || true
  cmp -s "$OUT_DIR/got-$f" "$src" && echo "ok: \\EFI\\InstantOS\\$f is the image's" || { echo "anywhere-test: FAIL $f differs"; fail=1; }
done
# The ESP's FAT, checked whole (an image of it alone).
dd if="$DISK" of="$OUT_DIR/esp.img" bs=1M skip=1 count=512 status=none
if fsck.fat -n "$OUT_DIR/esp.img" > "$OUT_DIR/fsck-esp.out" 2>&1; then echo "ok: the ESP's FAT is clean"
else echo "anywhere-test: FAIL fsck.fat on the ESP"; cat "$OUT_DIR/fsck-esp.out" | head -20; fail=1; fi
rm -f "$OUT_DIR/esp.img"
mdir -i "$ESP" ::/EFI/BOOT | grep -v "free\|Directory\|^$\|Volume" > "$OUT_DIR/esp-boot-after.txt" || true
dd if="$DISK" bs=1M skip=$((P2_OFF / 1048576)) count=64 status=none | sha256sum | cmp -s - "$OUT_DIR/p2.sha" \
  && echo "ok: partition 2 untouched" || { echo "anywhere-test: FAIL partition 2 changed"; fail=1; }

echo "== 3. boot from the firmware's entry alone"
mdel -i "$ESP" ::/EFI/BOOT/INSTANTOS.EFI ::/EFI/BOOT/INITRD
KEEP=1 KEEP_VARS=1 LOG="$OUT_DIR/boot2.log" OUT_DIR="$OUT_DIR" \
  "$ROOT/tools/boot/run-boot-disk.sh" 'installtest\] INSTALLED_BOOT_OK' 1800 || true
grep -a "\[iBoot\]\|\[boot\]\|\[storage\] root=\|\[efi\]\|\[installtest\]" "$OUT_DIR/boot2.log" | head -30
grep -aq "INSTALLED_BOOT_OK" "$OUT_DIR/boot2.log" && grep -aq "\[boot\] installed system" "$OUT_DIR/boot2.log" \
  && ! grep -aq "installtest\] FAIL" "$OUT_DIR/boot2.log" && echo "ok: the installed system booted from its entry" \
  || { echo "anywhere-test: FAIL the installed boot"; fail=1; }

if [ "$fail" = 0 ]; then echo "anywhere-test: PASS"; else echo "anywhere-test: FAIL"; fi
exit "$fail"
