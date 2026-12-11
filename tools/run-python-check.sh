#!/usr/bin/env bash
# Python inside Zandex (Linux with KVM, e.g. hippo): boots an image with bash
# (ISO, default build/iboot.iso) and an ext4 root holding the Store item of
# tools/build-python.sh under /usr and tools/python-port/autorun.sh as
# /autorun.sh, which checks the interpreter and its modules, runs a selection
# of CPython's own tests (tools/python-port/known lists the test modules whose
# failures are understood: GAP lines) and installs a package from PyPI with pip.
# FROM_STORE=1 leaves Python off the disk, so the guest gets it from the real
# Store first. Passes only with "PYCHECK SCORE ... fail=0".
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${OUT_DIR:-$ROOT/build/python-check}"
ISO="${ISO:-$ROOT/build/iboot.iso}"
mkdir -p "$OUT"
[ -f "$ISO" ] || { echo "missing $ISO" >&2; exit 2; }
[ -n "${FROM_STORE:-}" ] || [ -x "$ROOT/build/python/item/files/bin/python3" ] || { echo "run tools/build-python.sh first" >&2; exit 2; }

w=$(mktemp -d "$HOME/python-check.XXXXXX"); trap 'rm -rf "$w"' EXIT
mkdir -p "$w/stage/tmp" "$w/stage/root" "$w/stage/usr" "$w/stage/Apps" "$w/stage/pytest"
[ -n "${FROM_STORE:-}" ] || cp -a "$ROOT/build/python/item/files/." "$w/stage/usr/"
# The test suite is not in the item (it is large and nobody runs it): from the
# source tree tools/build-python.sh unpacked, on the check's disk only.
PY_SRC="${PY_SRC:-$(ls -d "$HOME"/python-port/Python-3.13.*/ 2>/dev/null | tail -1)}"
[ -d "$PY_SRC/Lib/test" ] || { echo "no CPython source tree with Lib/test (PY_SRC)" >&2; exit 2; }
mkdir -p "$w/stage/usr/lib/python3.13"
cp -a "$PY_SRC/Lib/test" "$w/stage/usr/lib/python3.13/test"
# test.support probes strftime("%4Y") at import, and mlibc aborts the process on
# a conversion it does not know (tools/mlibc/instantos-strftime.patch fixes it,
# once mlibc is rebuilt with it): without the probe, every test module can run.
if [ -z "${MLIBC_STRFTIME_FIXED:-}" ]; then
  sed -i 's|has_strftime_extensions = time.strftime("%4Y") != "%4Y"|pass  # mlibc aborts on %4Y|' \
    "$w/stage/usr/lib/python3.13/test/support/__init__.py"
fi
cp "$ROOT/tools/python-port/known" "$w/stage/pytest/known" 2>/dev/null || true
cp "$ROOT/tools/python-port/autorun.sh" "$w/stage/autorun.sh"
truncate -s 3G "$w/disk.img"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d "$w/stage" "$w/disk.img"
cp --sparse=always "$w/disk.img" "$OUT/python-check.img"

OVMF_CODE="${OVMF_CODE:-/usr/share/edk2/x64/OVMF_CODE.4m.fd}"
cp "${OVMF_VARS_SRC:-/usr/share/edk2/x64/OVMF_VARS.4m.fd}" "$OUT/vars.fd"
if [ -w /dev/kvm ] && [ "${QEMU_ACCEL:-}" != tcg ]; then ACCEL=(-accel kvm -cpu host); else ACCEL=(-accel tcg,thread=multi -cpu max); fi
T="${CHECK_TIMEOUT:-5400}"
rm -f "$OUT/serial.log"
timeout "$T" qemu-system-x86_64 \
  -drive if=pflash,format=raw,readonly=on,file="$OVMF_CODE" -drive if=pflash,format=raw,file="$OUT/vars.fd" \
  -drive file="$ISO",media=cdrom -display none -vga std "${ACCEL[@]}" \
  -device ich9-ahci,id=ahci -drive id=d0,file="$OUT/python-check.img",if=none,format=raw -device ide-hd,drive=d0,bus=ahci.0 \
  -device virtio-net-pci,disable-legacy=on,disable-modern=off,netdev=net0 -netdev user,id=net0 \
  -fw_cfg name=opt/instantos/autologin,string=root \
  -chardev file,id=serial0,path="$OUT/serial.log" -serial chardev:serial0 -monitor none \
  -m "${QEMU_MEM:-4G}" -smp "${QEMU_SMP:-4}" -no-reboot &
QPID=$!
for _ in $(seq 1 "$T"); do
  grep -aq PYCHECK_DONE "$OUT/serial.log" 2>/dev/null && { sleep 2; break; }
  kill -0 $QPID 2>/dev/null || break
  sleep 1
done
kill $QPID 2>/dev/null; wait $QPID 2>/dev/null
grep -a "PYCHECK\|PYOUT\|GAP:" "$OUT/serial.log"
grep -a -c "User process crash" "$OUT/serial.log" | sed 's/^/user process crashes: /'
grep -aq "PYCHECK SCORE .* fail=0" "$OUT/serial.log"
