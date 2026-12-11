#!/usr/bin/env bash
# Linux's Wi-Fi stack in the OS (plans/linux-drivers.md step 3): boots the
# system's drivers (linux-wireless: cfg80211, mac80211, mac80211_hwsim) with
# the disk's /drivers/mac80211_hwsim.conf, so two simulated radios come up,
# and runs the programs in PROGRAMS through the thread suite's runner.
# Passes with "[threads] SCORE ... fail=0".
#   WPA=1  also hostapd and wpa_supplicant (tools/linux-port/build-hostap.sh):
#          WPA2-PSK between the two radios, then DHCP (wlan0 192.168.77.1 by
#          hand and a DHCP server, the kernel's client on wlan1), ping both
#          ways, UDP echo and 256 KiB of TCP across them (the IPv4 stack's
#          interfaces: a packet between two local addresses crosses the link).
#   QEMU_ACCEL=kvm (hippo) or QEMU_WIN=1; OUT_DIR, BUILD_DIR as the suites'.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
OUT_DIR="${OUT_DIR:-$BUILD_DIR/hwsim-check}"
MLIBC_ROOT="$BUILD_DIR/mlibc-root"
[ -f "$MLIBC_ROOT/lib/libc.so" ] || { echo "mlibc is not built (tools/build-mlibc.sh)" >&2; exit 2; }
[ -f "$BUILD_DIR/drivers/linux-wireless.idrv" ] || { echo "linux-wireless is not built (tools/linux-port/fetch-linux.sh, then cmake)" >&2; exit 2; }
mkdir -p "$OUT_DIR"
export PATH="/usr/lib/llvm-20/bin:$PATH"
CFLAGS="--target=x86_64-unknown-elf -fPIE -fno-stack-protector -O2 -nostdlibinc -isystem $MLIBC_ROOT/include -D_GNU_SOURCE -Wall"
LDFLAGS="--target=x86_64-unknown-elf -pie -nostdlib -fuse-ld=lld -L$MLIBC_ROOT/lib -Wl,--dynamic-linker,/lib/mlibc/ld-instantos.so -Wl,-rpath,/lib/mlibc $MLIBC_ROOT/lib/crt1.o"
clang $CFLAGS -c "$ROOT/tools/linux-port/hwsim-probe.c" -o "$OUT_DIR/hwsim-probe.o"
clang $LDFLAGS -o "$OUT_DIR/hwsim-probe" "$OUT_DIR/hwsim-probe.o" -lc
EXTRA="bin/hwsim-probe:$OUT_DIR/hwsim-probe ${HWSIM_EXTRA_INITRD:-}"
if [ "${WPA:-0}" = 1 ]; then
  for f in hostapd wpa_supplicant; do
    [ -f "$BUILD_DIR/hostap/$f" ] || { echo "$f is not built (tools/linux-port/build-hostap.sh)" >&2; exit 2; }
    EXTRA="$EXTRA bin/$f:$BUILD_DIR/hostap/$f lib/hwsim/$f.conf:$ROOT/tools/linux-port/hwsim/$f.conf"
  done
  PROGRAMS="${PROGRAMS:-\"/bin/hwsim-probe wpa\"}"
fi
for lib in ld-instantos.so libc.so libm.so libdl.so libpthread.so librt.so; do
  [ -f "$MLIBC_ROOT/lib/$lib" ] && EXTRA="$EXTRA lib/mlibc/$lib:$MLIBC_ROOT/lib/$lib"
done
PROGRAMS="${PROGRAMS:-\"/bin/hwsim-probe\"}"
printf '#define PROGRAMS %s\n#include "%s"\n' "$PROGRAMS" "$ROOT/tools/thread-suite/runner.c" > "$OUT_DIR/runner_main.c"

if [ "${SKIP_BUILD:-0}" != 1 ]; then
  RUNNER_SRC="$OUT_DIR/runner_main.c" EXTRA_INITRD="$EXTRA" BUILD_DIR="$BUILD_DIR" OUT_DIR="$OUT_DIR" \
    "$ROOT/tools/os-testsuite/build-testsuite-iso.sh"
fi
# The suite's disk with the switch that starts the simulated radios.
DISK="$OUT_DIR/hwsim.img"
cp "$OUT_DIR/ext4.img" "$DISK"
printf 'radios=2\n' > "$OUT_DIR/mac80211_hwsim.conf"
debugfs -w -R "mkdir /drivers" "$DISK?offset=1048576" >/dev/null 2>&1 || true
debugfs -w -R "write $OUT_DIR/mac80211_hwsim.conf /drivers/mac80211_hwsim.conf" "$DISK?offset=1048576" >/dev/null

# The NIC stays (QEMU_NIC): the kernel takes the first device it is given.
SKIP_BUILD=1 SUITE_DISK="$DISK" SUITE_TAG=threads BUILD_DIR="$BUILD_DIR" OUT_DIR="$OUT_DIR" \
QEMU_NIC="${QEMU_NIC:-virtio-net-pci,disable-legacy=on,disable-modern=off}" \
QEMU_SMP="${QEMU_SMP:-2}" QEMU_TIMEOUT="${QEMU_TIMEOUT:-300}" exec "$ROOT/tools/run-os-testsuite.sh"
