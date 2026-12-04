#!/usr/bin/env bash
# Read-only mounts suite: boots InstantOS with one GPT disk
# (tools/disks-suite/make-disk.sh: an InstantOS ext4 root beside FAT32, ext4,
# NTFS, unknown and Microsoft-reserved partitions) and the runner
# tools/disks-suite/runner.c as /bin/login, which checks that every other
# partition is mounted read-only at /XTDrives/<label> (/mnt is its old name) with the right contents and
# that every write path fails with EROFS. Afterwards the host checks that no
# byte outside the root partition changed (the GPT areas and every other
# partition, by sha256).
#
#   QEMU_WIN=1        Windows' QEMU with WHPX (the default under WSL)
#   QEMU_ACCEL=kvm    Linux's QEMU with KVM (the default elsewhere; TCG is refused)
#   QEMU_SMP=N        CPUs (default 2)
#   QEMU_SHOW=1       with QEMU_WIN: a window to watch the run
#   QEMU_TIMEOUT=S    seconds to wait for "[disks] END" (default 600)
#   SKIP_BUILD=1      reuse the suite ISO (build/disks-suite/os-testsuite.iso)
#   SKIP_CMAKE=1      rebuild the ISO but only repack the runner (no kernel build)
#   SKIP_DISK_BUILD=1 reuse build/disks-suite/disks.img
#   ALLOW_OTHER_QEMU=1  run although another qemu-system-x86_64 is running
#
# Exits 0 only with "[disks] SCORE ... fail=0 ...", unchanged checksums and no
# crash or panic in the serial log.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
OUT_DIR="${OUT_DIR:-$BUILD_DIR/disks-suite}"
SUITE="$ROOT/tools/disks-suite"
LOG="$OUT_DIR/disks.serial.log"
QEMU_SMP="${QEMU_SMP:-2}"
QEMU_TIMEOUT="${QEMU_TIMEOUT:-600}"
ISO="$OUT_DIR/os-testsuite.iso"
IMG="$OUT_DIR/disks.img"
RUN_IMG="$OUT_DIR/disks.run.img"
mkdir -p "$OUT_DIR"

in_wsl() { grep -qi microsoft /proc/version 2>/dev/null; }
if [ -z "${QEMU_WIN:-}" ]; then
  if [ "${QEMU_ACCEL:-}" = kvm ]; then QEMU_WIN=0
  elif in_wsl; then QEMU_WIN=1
  else QEMU_WIN=0; fi
fi
if [ "$QEMU_WIN" != 1 ]; then
  QEMU_ACCEL="${QEMU_ACCEL:-kvm}"
  [ "$QEMU_ACCEL" = kvm ] || { echo "disks: only QEMU_WIN=1 (WHPX) or QEMU_ACCEL=kvm; TCG is too slow" >&2; exit 2; }
  [ -e /dev/kvm ] || { echo "disks: no /dev/kvm (use QEMU_WIN=1 under WSL)" >&2; exit 2; }
fi

# Another QEMU may hold a disk image or the CPUs.
if [ "${ALLOW_OTHER_QEMU:-0}" != 1 ]; then
  others=""
  if [ "$QEMU_WIN" = 1 ]; then
    others="$(tasklist.exe /FI "IMAGENAME eq qemu-system-x86_64.exe" /NH 2>/dev/null | tr -d '\r' | grep -i qemu-system || true)"
  else
    others="$(pgrep -a qemu-system-x86 || true)"
  fi
  if [ -n "$others" ]; then
    echo "disks: another QEMU is running (ALLOW_OTHER_QEMU=1 to go on):" >&2
    echo "$others" >&2
    exit 2
  fi
fi

if [ "${SKIP_BUILD:-0}" != 1 ]; then
  RUNNER_SRC="$SUITE/runner.c" OUT_DIR="$OUT_DIR" SKIP_DISK=1 BUILD_DIR="$BUILD_DIR" \
    "$ROOT/tools/os-testsuite/build-testsuite-iso.sh"
fi
[ -f "$ISO" ] || { echo "disks: missing $ISO" >&2; exit 2; }
if [ "${SKIP_DISK_BUILD:-0}" != 1 ] || [ ! -f "$IMG" ] || [ ! -f "$IMG.regions" ]; then
  OUT_DIR="$OUT_DIR" "$SUITE/make-disk.sh" "$IMG"
fi

# Boot a copy, so reruns start from the built disk.
cp "$IMG" "$RUN_IMG"
cp "$IMG.regions" "$RUN_IMG.regions"
"$SUITE/make-disk.sh" --checksum "$RUN_IMG" > "$OUT_DIR/checksums.before"

rm -f "$LOG"
if [ "$QEMU_WIN" = 1 ]; then
  QEMU_ACCEL=whpx
  # shellcheck source=lib/qemu-win.sh
  . "$ROOT/tools/lib/qemu-win.sh"
  PIDDIR="$OUT_DIR/qemu-win"
  qemu_win_start "$PIDDIR" \
    -drive "file=$(winpath "$ISO"),media=cdrom" \
    -device ich9-ahci,id=ahci \
    -drive "id=disk0,file=$(winpath "$RUN_IMG"),if=none,format=raw" \
    -device ide-hd,drive=disk0,bus=ahci.0 \
    -nic none -vga std -m "${QEMU_MEM:-1G}" -smp "$QEMU_SMP" \
    -display "$QEMU_DISPLAY_WIN" -monitor none \
    -serial "file:$(winpath "$LOG")" -no-shutdown -no-reboot ${QEMU_EXTRA_ARGS:-}
  qemu_pid="$QEMU_WIN_PID"
  stop_qemu() {
    local wpid=""
    [ -f "$PIDDIR/qemu.pid" ] && wpid="$(tr -dc 0-9 < "$PIDDIR/qemu.pid")"
    qemu_win_stop "$PIDDIR"
    # Wait until Windows has closed the image before reading it.
    if [ -n "$wpid" ]; then
      for _ in $(seq 1 30); do
        tasklist.exe /FI "PID eq $wpid" /NH 2>/dev/null | grep -qi qemu || break
        sleep 0.5
      done
    fi
  }
else
  QEMU="${QEMU:-qemu-system-x86_64}"
  OVMF_CODE="${OVMF_CODE:-/usr/share/edk2/x64/OVMF_CODE.4m.fd}"
  OVMF_VARS_TEMPLATE="${OVMF_VARS_TEMPLATE:-/usr/share/edk2/x64/OVMF_VARS.4m.fd}"
  OVMF_VARS="$OUT_DIR/OVMF_VARS.fd"
  cp "$OVMF_VARS_TEMPLATE" "$OVMF_VARS"
  "$QEMU" \
    -drive "if=pflash,format=raw,readonly=on,file=$OVMF_CODE" \
    -drive "if=pflash,format=raw,file=$OVMF_VARS" \
    -drive "file=$ISO,media=cdrom" \
    -device ich9-ahci,id=ahci \
    -drive "id=disk0,file=$RUN_IMG,if=none,format=raw" \
    -device ide-hd,drive=disk0,bus=ahci.0 \
    -nic none -accel kvm -cpu max,+tsc -m "${QEMU_MEM:-1G}" -smp "$QEMU_SMP" \
    -display none -monitor none \
    -serial "file:$LOG" -no-shutdown -no-reboot ${QEMU_EXTRA_ARGS:-} &
  qemu_pid=$!
  stop_qemu() { kill "$qemu_pid" 2>/dev/null || true; wait "$qemu_pid" 2>/dev/null || true; }
fi
trap stop_qemu EXIT

# The runner sleeps forever after END, so stop QEMU as soon as it appears.
start=$SECONDS
result=timeout
while kill -0 "$qemu_pid" 2>/dev/null; do
  if grep -aq '\[disks\] END' "$LOG" 2>/dev/null; then result=done; break; fi
  [ $((SECONDS - start)) -ge "$QEMU_TIMEOUT" ] && break
  sleep 2
done
[ "$result" = timeout ] && ! kill -0 "$qemu_pid" 2>/dev/null && result=qemu-exited
stop_qemu
trap - EXIT
wait "$qemu_pid" 2>/dev/null || true
elapsed=$((SECONDS - start))

status=0
echo "disks: smp=$QEMU_SMP accel=$QEMU_ACCEL result=$result elapsed=${elapsed}s log=$LOG"
[ -f "$LOG" ] || { echo "disks: no serial log" >&2; exit 1; }

echo "== kernel mount lines"
grep -a '\[mount\]' "$LOG" || echo "(no [mount] lines)"
# The kernel's own account of every partition of make-disk.sh's layout.
for want in '/XTDrives/EFI-TEST: fat32, read-only' 'disk0p2: skipped (the root)' '/XTDrives/Data-Disk: ext4, read-only' \
            'disk0p4: skipped (unknown filesystem)' 'disk0p5: skipped (Microsoft reserved)' \
            '/XTDrives/Win-Data: ntfs, read-only' '/XTDrives/disk0p7: ntfs, read-only' '/XTDrives/Second: ext4, read-only'; do
  if ! grep -aqF "[mount] $want" "$LOG"; then
    echo "disks: missing kernel line: [mount] $want" >&2
    status=1
  fi
done

if grep -anE 'Unknown Instruction|User process crash|KERNEL PANIC|panic' "$LOG"; then
  echo "disks: crash or panic in the serial log" >&2
  status=1
fi
grep -anE '  FAIL: |  GAP: ' "$LOG" || true

"$SUITE/make-disk.sh" --checksum "$RUN_IMG" > "$OUT_DIR/checksums.after"
if diff -u "$OUT_DIR/checksums.before" "$OUT_DIR/checksums.after" > "$OUT_DIR/checksums.diff"; then
  echo "disks: every region outside the root is unchanged ($(wc -l < "$OUT_DIR/checksums.after") regions)"
else
  echo "disks: REGIONS OUTSIDE THE ROOT CHANGED:" >&2
  grep '^+[^+]' "$OUT_DIR/checksums.diff" | cut -c2- | awk '{print "  " $1 " (offset " $2 ", " $3 " bytes)"}' >&2
  status=1
fi

score="$(grep -a '\[disks\] SCORE' "$LOG" | tail -1 || true)"
if [ -z "$score" ]; then
  echo "disks: no SCORE line (last serial lines below)" >&2
  tail -20 "$LOG" >&2
  exit 1
fi
echo "$score"
case "$score" in
  *" fail=0 "*) ;;
  *) status=1 ;;
esac
exit $status
