#!/usr/bin/env bash
# inotify (src/fs/inotify.cpp) in the OS: tools/inotify-check/run.sh from Git
# Bash, with build/iboot.iso and build/mlibc-root built; about 40 s under WHPX.
# The test runs on this Linux first (its expectations are Linux's), then in the
# OS on ext4 and in /tmp.
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
if [ "${1:-}" = --prepare ]; then   # the Linux half
  here="$root/tools/inotify-check"; w=$(mktemp -d); trap 'rm -rf "$w"' EXIT
  export PATH="/usr/lib/llvm-20/bin:$PATH" MLIBC_ROOT="$root/build/mlibc-root"
  cc -O1 -D_GNU_SOURCE -Wno-unused-result -o "$w/host" "$here/inotify_test.c" -lpthread
  mkdir "$w/work"; "$w/host" "$w/work"
  mkdir -p "$w"/s/{root,tmp,usr/bin,Apps,Users,config}
  bash "$root/tools/ladybird-port/instantos-cc" -O1 -D_GNU_SOURCE -Wno-unused-result \
    -o "$w/s/usr/bin/inotify-test" "$here/inotify_test.c"
  cat > "$w/s/autorun.sh" <<'A'
PATH=/bin:/usr/bin
mkdir -p /root/ino /tmp/ino
inotify-test /root/ino > /dev/console 2>&1
inotify-test /tmp/ino > /dev/console 2>&1
echo "[inotify] END" > /dev/console
sync; reboot
A
  truncate -s 128M "$w/d.img"
  /sbin/mke2fs -q -F -b 4096 -L InstantOS \
    -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
    -E lazy_itable_init=0,lazy_journal_init=0,root_owner=0:0 -d "$w/s" "$w/d.img"
  cp "$w/d.img" "$root/build/inotify-check.img"
  exit
fi
cd "$root"
MSYS_NO_PATHCONV=1 wsl.exe -d "${WSL_DISTRO:-Ubuntu}" --exec bash tools/inotify-check/run.sh --prepare
fw="${QEMU_DIR:-/c/Program Files/qemu}"
log=build/inotify-check.log; rm -f "$log"; cp "$fw/share/edk2-i386-vars.fd" build/inotify-vars.fd
timeout 180 "$fw/qemu-system-x86_64.exe" -machine q35 -accel whpx,kernel-irqchip=off -m 2G -smp 2 -display none \
  -drive "if=pflash,format=raw,readonly=on,file=$fw/share/edk2-x86_64-code.fd" \
  -drive if=pflash,format=raw,file=build/inotify-vars.fd \
  -drive file=build/inotify-check.img,format=raw,if=none,id=d -device ich9-ahci,id=ahci \
  -device ide-hd,drive=d,bus=ahci.0 -cdrom build/iboot.iso -boot d -nic none \
  -fw_cfg name=opt/instantos/autologin,string=root -serial "file:$log" -no-reboot || true
grep -a '\[inotify\]\|PANIC\|User process crash\|freed twice' "$log" || tail -20 "$log"
[ "$(grep -ac 'SCORE .* fail=0' "$log")" = 2 ] && ! grep -aq 'User process crash\|PANIC' "$log" && echo "[inotify-check] OK"
