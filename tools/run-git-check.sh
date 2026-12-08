#!/usr/bin/env bash
# Git inside InstantOS (Linux with KVM, e.g. hippo; TCG elsewhere, slowly):
# boots build/iboot.iso with an ext4 root holding the Store item of
# tools/build-git.sh under /usr and tools/git-port/autorun.sh as /autorun.sh,
# which drives git through a repository's life (commits, merges, a conflict,
# rebase, stash, tags, worktrees, bisect, gc/fsck, a bare remote, clones,
# submodules) and, with the internet, clones over https from github.com.
# FROM_STORE=1 leaves Git off the disk, so the guest gets it from the real
# Store first. GITCHECK_NET=0 skips the https checks.
# Passes only with "GITCHECK SCORE ... fail=0".
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${OUT_DIR:-$ROOT/build/git-check}"
ISO="${ISO:-$ROOT/build/iboot.iso}"
mkdir -p "$OUT"
[ -f "$ISO" ] || { echo "missing $ISO" >&2; exit 2; }
[ -n "${FROM_STORE:-}" ] || [ -f "$ROOT/build/git/item/files/bin/git" ] || { echo "run tools/build-git.sh first" >&2; exit 2; }

w=$(mktemp -d "$HOME/git-check.XXXXXX"); trap 'rm -rf "$w"' EXIT
mkdir -p "$w/stage/tmp" "$w/stage/root" "$w/stage/usr" "$w/stage/Apps"
[ -n "${FROM_STORE:-}" ] || cp -a "$ROOT/build/git/item/files/." "$w/stage/usr/"
sed "s/^export PATH=/export GITCHECK_NET=${GITCHECK_NET:-1} PATH=/" "$ROOT/tools/git-port/autorun.sh" > "$w/stage/autorun.sh"
truncate -s 1G "$w/disk.img"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d "$w/stage" "$w/disk.img"
cp "$w/disk.img" "$OUT/git-check.img"

OVMF_CODE="${OVMF_CODE:-/usr/share/edk2/x64/OVMF_CODE.4m.fd}"
cp "${OVMF_VARS_SRC:-/usr/share/edk2/x64/OVMF_VARS.4m.fd}" "$OUT/vars.fd"
if [ -w /dev/kvm ] && [ "${QEMU_ACCEL:-}" != tcg ]; then ACCEL=(-accel kvm -cpu host); else ACCEL=(-accel tcg,thread=multi -cpu max); fi
rm -f "$OUT/serial.log"
timeout "${CHECK_TIMEOUT:-600}" qemu-system-x86_64 \
  -drive if=pflash,format=raw,readonly=on,file="$OVMF_CODE" -drive if=pflash,format=raw,file="$OUT/vars.fd" \
  -drive file="$ISO",media=cdrom -display none -vga std "${ACCEL[@]}" \
  -device ich9-ahci,id=ahci -drive id=d0,file="$OUT/git-check.img",if=none,format=raw -device ide-hd,drive=d0,bus=ahci.0 \
  -device virtio-net-pci,disable-legacy=on,disable-modern=off,netdev=net0 -netdev user,id=net0 \
  -fw_cfg name=opt/instantos/autologin,string=root \
  -chardev file,id=serial0,path="$OUT/serial.log" -serial chardev:serial0 -monitor none \
  -m "${QEMU_MEM:-3G}" -smp "${QEMU_SMP:-2}" -no-reboot &
QPID=$!
for _ in $(seq 1 "${CHECK_TIMEOUT:-600}"); do
  grep -aq GITCHECK_DONE "$OUT/serial.log" 2>/dev/null && { sleep 2; break; }
  kill -0 $QPID 2>/dev/null || break
  sleep 1
done
kill $QPID 2>/dev/null; wait $QPID 2>/dev/null
grep -a "GITCHECK" "$OUT/serial.log"
grep -a -c "User process crash" "$OUT/serial.log" | sed 's/^/user process crashes: /'
grep -aq "GITCHECK SCORE .* fail=0" "$OUT/serial.log"
