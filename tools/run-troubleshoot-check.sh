#!/usr/bin/env bash
# Troubleshoot (iboot's F9 menu) and going back to the previous version, on a
# disk shaped like an installed PC (WSL; Windows' QEMU with WHPX):
#   1  ESP: \EFI\BOOT\BOOTX64.EFI (iboot) and \EFI\InstantOS with iboot.cfg
#      (root=, kernel=, initrd=), kernel.efi(.old), initrd(.old) and
#      "previous" (an update was installed, a previous version is kept)
#   3  the installed root (tools/update-check/stage-installed.py) as an update
#      to 0.1.0-test.2 leaves it: /config/update/previous holds 0.1.0-dev's
#      manifest and the file the update removed
# Boots:
#   a, b  cut short (before update-manager calls the start good): two failed
#         starts of the new version
#   c     no key: Troubleshoot opens by itself with Go back chosen and 30 s
#         to go; it goes back (kernel: "[update] back on Zandex"), and
#         update-manager puts the ESP's .old boot files back and removes the
#         marker
#   d     F9 held: the menu opens; Go back is greyed out now; Down, Enter
#         chooses "Start with safe settings" ("[boot] safe settings")
# Screendumps in OUT_DIR. Exit 0 only if every check passes.
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="$ROOT/build"
OUT="${OUT_DIR:-$BUILD/troubleshoot-check}"
PORT="${QMP_PORT:-4461}"
rm -rf "$OUT"; mkdir -p "$OUT"
BOOT="$BUILD/iso/EFI/BOOT"
for f in BOOTX64.EFI INSTANTOS.EFI INITRD; do [ -f "$BOOT/$f" ] || { echo "build the iso target" >&2; exit 2; }; done

# --- the disk ----------------------------------------------------------------
DISK="$OUT/disk.img"
truncate -s 3G "$DISK"
sfdisk -q "$DISK" <<P
label: gpt
first-lba: 2048
start=2048, size=600MiB, type=C12A7328-F81F-11D2-BA4B-00A0C93EC93B, uuid=11111111-1111-4111-8111-111111111111, name="EFI system partition"
size=64MiB, type=EBD0A0A2-B9E5-4433-87C0-68B6B72699C7, uuid=22222222-2222-4222-8222-222222222222, name="Windows"
type=9566FA50-7665-4F44-962E-113FD99CDC87, uuid=33333333-3333-4333-8333-333333333333, name="Zandex"
P
part() { sfdisk -d "$DISK" | awk -v n="$1" '/ : start=/ { i++; if (i == n) { gsub(/[ ,=]+/, " ");
  for (k = 1; k <= NF; k++) { if ($k == "start") s = $(k + 1); if ($k == "size") z = $(k + 1) } print s * 512, z * 512 } }'; }
read -r ESP_OFF ESP_SIZE < <(part 1)
read -r ROOT_OFF ROOT_SIZE < <(part 3)
ESP="$DISK@@$ESP_OFF"
mformat -i "$ESP" -F -T $((ESP_SIZE / 512)) -v ESP ::
mmd -i "$ESP" ::/EFI ::/EFI/BOOT ::/EFI/InstantOS
mcopy -i "$ESP" "$BOOT/BOOTX64.EFI" ::/EFI/BOOT/BOOTX64.EFI
printf 'root=33333333-3333-4333-8333-333333333333 kernel=\\EFI\\InstantOS\\kernel.efi initrd=\\EFI\\InstantOS\\initrd\n' > "$OUT/iboot.cfg"
printf 'version=0.1.0-dev\n' > "$OUT/previous"
mcopy -i "$ESP" "$OUT/iboot.cfg" ::/EFI/InstantOS/iboot.cfg
mcopy -i "$ESP" "$BOOT/INSTANTOS.EFI" ::/EFI/InstantOS/kernel.efi
mcopy -i "$ESP" "$BOOT/INSTANTOS.EFI" ::/EFI/InstantOS/kernel.efi.old
mcopy -i "$ESP" "$BOOT/INITRD" ::/EFI/InstantOS/initrd
mcopy -i "$ESP" "$BOOT/INITRD" ::/EFI/InstantOS/initrd.old
mcopy -i "$ESP" "$OUT/previous" ::/EFI/InstantOS/previous

STAGE="$OUT/stage"
python3 "$ROOT/tools/update-check/stage-installed.py" "$BUILD" "$STAGE" >/dev/null
V=0.1.0-test.2
# what installing $V left: the new version file and manifest, an added file,
# a removed one kept in previous/ with the old manifest
mkdir -p "$STAGE/config/update/previous/files/bin"
cp "$STAGE/System/manifest" "$STAGE/config/update/previous/manifest"
mv "$STAGE/bin/net-smoke" "$STAGE/config/update/previous/files/bin/net-smoke"
cp "$STAGE/System/version" "$STAGE/config/update/previous/files/System-version.tmp"
mkdir -p "$STAGE/config/update/previous/files/System"
mv "$STAGE/config/update/previous/files/System-version.tmp" "$STAGE/config/update/previous/files/System/version"
printf 'version=%s\nchannel=alpha\n' "$V" > "$STAGE/System/version"
echo "added by $V" > "$STAGE/System/update-test.txt"
python3 - "$STAGE" "$V" <<'PY'
import hashlib, os, sys
stage, v = sys.argv[1:3]
lines = open(os.path.join(stage, "System/manifest")).read().splitlines()
out = []
for l in lines:
    p = l.split(" ", 4)
    if l.startswith("version "): l = "version " + v
    elif p[0] == "f" and p[4] == "bin/net-smoke": continue
    elif p[0] == "f" and p[4] == "System/version":
        d = open(os.path.join(stage, "System/version"), "rb").read()
        l = "f %s %d 644 System/version" % (hashlib.sha256(d).hexdigest(), len(d))
    out.append(l)
d = open(os.path.join(stage, "System/update-test.txt"), "rb").read()
out.append("f %s %d 644 System/update-test.txt" % (hashlib.sha256(d).hexdigest(), len(d)))
open(os.path.join(stage, "System/manifest"), "w").write("\n".join(out) + "\n")
PY
echo "installed $V" > "$STAGE/config/update/history"
mke2fs -q -F -t ext4 -L InstantOS -O "^metadata_csum,^64bit" -E offset="$ROOT_OFF" -d "$STAGE" "$DISK" "$((ROOT_SIZE / 1048576))M"
rm -rf "$STAGE"

# --- the boots ---------------------------------------------------------------
QMP() { python.exe "$(wslpath -w "$ROOT/tools/troubleshoot-check/qmp.py")" "$PORT" "$@"; }
WINOUT="$(wslpath -w "$OUT")"
boot() {   # NAME MARKER TIMEOUT: boots the disk in place with the variables kept
  KEEP=1 KEEP_VARS=$([ "$1" = a ] && echo 0 || echo 1) QEMU_WIN=1 DISK="$DISK" OUT_DIR="$OUT" LOG="$OUT/serial-$1.log" \
    QEMU_EXTRA="-qmp tcp:127.0.0.1:$PORT,server,nowait" \
    bash "$ROOT/tools/boot/run-boot-disk.sh" "$2" "$3" > "$OUT/run-$1.out" 2>&1
}
pass=0 fail=0
ok() { echo "TSCHECK PASS: $1"; pass=$((pass + 1)); }
no() { echo "TSCHECK FAIL: $1"; fail=$((fail + 1)); }

# a, b: cut short once the kernel runs
for b in a b; do
  boot "$b" '\[boot\] installed system' 120
  grep -aq '\[boot\] installed system' "$OUT/serial-$b.log" && ok "start $b reaches the installed root" || no "start $b"
done

# c: the menu by itself, then Go back after the count
( sleep 12; QMP shot "$WINOUT\\menu-auto.ppm" > /dev/null ) &
boot c '\[update\] went back to Zandex' 240
wait
grep -aq '\[update\] Troubleshoot asked to go back' "$OUT/serial-c.log" && ok "Troubleshoot opened by itself and went back" || no "no Go back after two failed starts"
grep -aq '\[update\] back on Zandex 0.1.0-dev' "$OUT/serial-c.log" && ok "the kernel put 0.1.0-dev back" || no "rollback ($(grep -a '\[update\]' "$OUT/serial-c.log" | head -3))"
grep -aq '\[update\] went back to Zandex 0.1.0-dev' "$OUT/serial-c.log" && ok "update-manager finished going back" || no "update-manager"
mdir -i "$ESP" ::/EFI/InstantOS > "$OUT/esp-after.txt" 2>&1
! grep -qi "previous" "$OUT/esp-after.txt" && ! grep -qi "\.old\|old " "$OUT/esp-after.txt" \
  && ok "the ESP's .old files and marker are gone" || no "ESP: $(tr '\n' ' ' < "$OUT/esp-after.txt")"
[ -s "$OUT/menu-auto.ppm" ] && ok "screendump of the menu" || no "no screendump"

# d: F9 by hand; Go back greyed; Down skips it to safe settings
( QMP spam f9 10; sleep 2; QMP shot "$WINOUT\\menu-f9.ppm" > /dev/null; QMP keys down ret ) &
boot d '\[boot\] safe settings' 120
wait
grep -aq '\[boot\] safe settings (Troubleshoot)' "$OUT/serial-d.log" && ok "F9 opens it; Down then Enter starts with safe settings" || no "F9 menu"
! grep -aq 'Troubleshoot asked to go back' "$OUT/serial-d.log" && ok "Go back is not offered any more" || no "went back again"
echo "TSCHECK SCORE pass=$pass fail=$fail"
[ "$fail" = 0 ]
