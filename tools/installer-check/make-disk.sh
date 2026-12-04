#!/usr/bin/env bash
# The installer check's disk (tools/installer-check/check.py): a GPT disk
# with an EFI system partition (FAT32, \EFI only) and another system's
# partition (basic data holding ext4 labelled "Linux", with a file), which
# the installer is to erase and install onto.
#   tools/installer-check/make-disk.sh DISK [SIZE_MB]
set -euo pipefail
DISK="$1"
SIZE_MB="${2:-2048}"
rm -f "$DISK"
truncate -s "${SIZE_MB}M" "$DISK"
sfdisk -q "$DISK" <<EOF
label: gpt
first-lba: 2048
start=2048, size=100MiB, type=C12A7328-F81F-11D2-BA4B-00A0C93EC93B, uuid=11111111-1111-4111-8111-111111111111, name="EFI system partition"
type=EBD0A0A2-B9E5-4433-87C0-68B6B72699C7, uuid=44444444-4444-4444-8444-444444444444, name="Basic data partition"
EOF
part() {   # <n> -> "offset size" in bytes
  sfdisk -d "$DISK" | awk -v n="$1" '
    / : start=/ { i++; if (i == n) { gsub(/[ ,=]+/, " "); for (k = 1; k <= NF; k++) {
              if ($k == "start") s = $(k + 1); if ($k == "size") z = $(k + 1) }
            print s * 512, z * 512 } }'
}
read -r ESP_OFF ESP_SIZE < <(part 1)
read -r P2_OFF P2_SIZE < <(part 2)
mformat -i "$DISK@@$ESP_OFF" -F -T $((ESP_SIZE / 512)) -v ESP ::
mmd -i "$DISK@@$ESP_OFF" ::/EFI
mke2fs -q -F -t ext4 -L Linux -E offset="$P2_OFF" "$DISK" "$((P2_SIZE / 1024))k"
echo "someone else's" > "$DISK.theirs"
debugfs -w -R "write $DISK.theirs /theirs.txt" "$DISK?offset=$P2_OFF" >/dev/null 2>&1
rm -f "$DISK.theirs"
echo "$P2_OFF"
