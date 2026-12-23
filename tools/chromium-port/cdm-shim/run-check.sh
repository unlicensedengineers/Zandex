#!/usr/bin/env bash
# The Widevine CDM inside Zandex (plans/widevine.md step 3; Linux with KVM,
# e.g. hippo): boots ISO (build/iboot.iso, with the Linux code ranges in its
# kernel) with an ext4 root holding build.sh zandex's cdm-probe and
# libzandex-cdm.so, the CDM copied from this machine's Chrome (CDM=..., it
# stays on this disk image and is never published), and make_sample.py's
# samples; /autorun.sh runs the probe, which loads the CDM, gets a license
# from Google's test server (the guest needs the internet) and decrypts.
# Passes only with "[cdmprobe] SCORE ... fail=0".
set -uo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$here/../../.." && pwd)"
OUT="${OUT_DIR:-$ROOT/build/cdm-check}"
ISO="${ISO:-$ROOT/build/iboot.iso}"
CDM="${CDM:-/opt/google/chrome/WidevineCdm/_platform_specific/linux_x64/libwidevinecdm.so}"
BIN="$here/out-zandex"
SYSROOT="${MLIBC_ROOT:-$ROOT/build/mlibc-root}"
mkdir -p "$OUT"
[ -f "$ISO" ] || { echo "missing $ISO" >&2; exit 2; }
[ -f "$CDM" ] || { echo "no CDM at $CDM (install Google Chrome, or CDM=...)" >&2; exit 2; }
[ -f "$BIN/cdm-probe" ] || { echo "run build.sh zandex first" >&2; exit 2; }

w=$(mktemp -d "$HOME/cdm-check.XXXXXX"); trap 'rm -rf "$w"' EXIT
mkdir -p "$w/stage/t" "$w/stage/tmp" "$w/stage/root" "$w/stage/usr/lib"
cp "$BIN/cdm-probe" "$BIN/libzandex-cdm.so" "$CDM" "$w/stage/t/"
python3 "$here/probe/make_sample.py" "$w/stage/t/angel-one.samples" || exit 1
# The probe's C++ runtime (the system has it only from the Store's libcxx).
for lib in libc++.so.1 libc++abi.so.1 libunwind.so.1; do
  src=$(find "$SYSROOT" -name "$lib" | head -1)
  [ -n "$src" ] && cp -L "$src" "$w/stage/usr/lib/"
done
cat > "$w/stage/autorun.sh" <<'EOF'
exec > /autorun.log 2>&1
export PATH=/usr/bin:/bin HOME=/root USER=root LANG=en_US.UTF-8 ZANDEX_CDM_LOG=1
echo CDMCHECK_BEGIN > /dev/console
for n in 1 2 3 4 5 6 7 8 9 10; do curl -s -o /dev/null --max-time 5 https://cwip-shaka-proxy.appspot.com/ && break; sleep 2; done
cd /t && ./cdm-probe /t/libwidevinecdm.so /t/libzandex-cdm.so --sample /t/angel-one.samples > /t/probe.log 2>&1
while IFS= read -r line; do echo "$line" > /dev/console; done < /t/probe.log
echo CDMCHECK_DONE > /dev/console
sync
EOF
truncate -s 512M "$w/disk.img"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d "$w/stage" "$w/disk.img"
cp "$w/disk.img" "$OUT/cdm-check.img"

OVMF_CODE="${OVMF_CODE:-/usr/share/edk2/x64/OVMF_CODE.4m.fd}"
cp "${OVMF_VARS_SRC:-/usr/share/edk2/x64/OVMF_VARS.4m.fd}" "$OUT/vars.fd"
if [ -w /dev/kvm ] && [ "${QEMU_ACCEL:-}" != tcg ]; then ACCEL=(-accel kvm -cpu host); else ACCEL=(-accel tcg,thread=multi -cpu max); fi
rm -f "$OUT/serial.log"
timeout "${CHECK_TIMEOUT:-300}" qemu-system-x86_64 \
  -drive if=pflash,format=raw,readonly=on,file="$OVMF_CODE" -drive if=pflash,format=raw,file="$OUT/vars.fd" \
  -drive file="$ISO",media=cdrom -display none -vga std "${ACCEL[@]}" \
  -device ich9-ahci,id=ahci -drive id=d0,file="$OUT/cdm-check.img",if=none,format=raw -device ide-hd,drive=d0,bus=ahci.0 \
  -device virtio-net-pci,disable-legacy=on,disable-modern=off,netdev=net0 -netdev user,id=net0 \
  -fw_cfg name=opt/instantos/autologin,string=root \
  -chardev file,id=serial0,path="$OUT/serial.log" -serial chardev:serial0 -monitor none \
  -m "${QEMU_MEM:-3G}" -smp "${QEMU_SMP:-2}" -no-reboot &
QPID=$!
for _ in $(seq 1 "${CHECK_TIMEOUT:-300}"); do
  grep -aq CDMCHECK_DONE "$OUT/serial.log" 2>/dev/null && { sleep 2; break; }
  kill -0 $QPID 2>/dev/null || break
  sleep 1
done
kill $QPID 2>/dev/null; wait $QPID 2>/dev/null
grep -a "\[cdmprobe\]\|\[cdm-shim\]\|\[linux\]" "$OUT/serial.log"
grep -a -c "User process crash" "$OUT/serial.log" | sed 's/^/user process crashes: /'
grep -aq "\[cdmprobe\] SCORE .* fail=0" "$OUT/serial.log"
