#!/usr/bin/env bash
# hostapd and wpa_supplicant 2.11 for Zandex (plans/linux-drivers.md step 3):
# the Wi-Fi stack's own user space, over nl80211 (Linux's cfg80211 in the
# linux-wireless module). Built with the Ladybird port's instantos-cc against
# mlibc and OpenWrt's libnl-tiny (static), crypto internal (no OpenSSL).
# EAPOL goes over nl80211's control port, so no AF_PACKET socket is needed;
# no control interface (it wants unbound datagram AF_UNIX sockets).
#   Output: build/hostap/{hostapd,wpa_supplicant}. WORK_DIR (~/hostap-port).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
export MLIBC_ROOT="${MLIBC_ROOT:-$BUILD_DIR/mlibc-root}"
WORK_DIR="${WORK_DIR:-$HOME/hostap-port}"
OUT_DIR="$BUILD_DIR/hostap"
CC="$ROOT/tools/ladybird-port/instantos-cc"
export PATH="/usr/lib/llvm-20/bin:$PATH"
VERSION=2.11
HOSTAPD_SHA256=2b3facb632fd4f65e32f4bf82a76b4b72c501f995a4f62e330219fe7aed1747a
WPAS_SHA256=912ea06f74e30a8e36fbb68064d6cdff218d8d591db0fc5d75dee6c81ac7fc0a
LIBNL_TINY_COMMIT=40493a655d8caa2ccf5206dde1e733abe2920432
[ -f "$MLIBC_ROOT/lib/libc.so" ] || { echo "mlibc is not built" >&2; exit 2; }

mkdir -p "$WORK_DIR" "$OUT_DIR"
cd "$WORK_DIR"
for f in hostapd-$VERSION.tar.gz:$HOSTAPD_SHA256 wpa_supplicant-$VERSION.tar.gz:$WPAS_SHA256; do
  name="${f%%:*}"; sum="${f##*:}"
  [ -f "$name" ] || curl -fsSLO "https://w1.fi/releases/$name"
  echo "$sum  $name" | sha256sum -c --quiet - || { echo "$name: wrong checksum" >&2; exit 1; }
done
if [ ! -d libnl-tiny/.git ] || [ "$(git -C libnl-tiny rev-parse HEAD)" != "$LIBNL_TINY_COMMIT" ]; then
  rm -rf libnl-tiny
  git clone -q https://git.openwrt.org/project/libnl-tiny.git libnl-tiny
  git -C libnl-tiny checkout -q "$LIBNL_TINY_COMMIT"
fi
git -C libnl-tiny checkout -q -- .
patch -d libnl-tiny -p1 --quiet < "$ROOT/tools/linux-port/libnl-tiny.patch"

# Linux's uapi headers (linux/if.h, linux/nl80211.h ...) from the pinned
# source (fetch-linux.sh), after mlibc's own (-idirafter).
LINUX_SRC="${LINUX_SRC:-$HOME/linux-port/linux-6.12.121}"
UAPI="$WORK_DIR/uapi"
if [ ! -f "$UAPI/include/linux/nl80211.h" ]; then
  make -s -C "$LINUX_SRC" ARCH=x86 INSTALL_HDR_PATH="$UAPI" headers_install
fi
UAPI_FLAGS="-idirafter $UAPI/include -include $ROOT/tools/linux-port/hostap-compat.h"

# libnl-tiny: its few sources into a static library.
NL="$WORK_DIR/libnl-tiny"
rm -rf "$NL/out"; mkdir -p "$NL/out"
for c in "$NL"/*.c; do
  "$CC" -O2 -fPIC -D_GNU_SOURCE -I"$NL/include" $UAPI_FLAGS -c "$c" -o "$NL/out/$(basename "${c%.c}").o"
done
llvm-ar rcs "$NL/out/libnl-tiny.a" "$NL"/out/*.o
"$CC" -O2 -D_GNU_SOURCE -c "$ROOT/tools/linux-port/hostap-compat.c" -o "$WORK_DIR/hostap-compat.o"

common_config() {
  cat <<EOF
CONFIG_DRIVER_NL80211=y
CONFIG_LIBNL_TINY=y
CONFIG_TLS=internal
CONFIG_INTERNAL_LIBTOMMATH=y
CONFIG_CRYPTO=internal
CONFIG_IEEE80211N=y
CONFIG_IEEE80211AC=y
CONFIG_OS=unix
CC=$CC
CFLAGS += -O2 -D_GNU_SOURCE -I$NL/include $UAPI_FLAGS -DCONFIG_LIBNL20
LDFLAGS += -L$NL/out
LIBS += $WORK_DIR/hostap-compat.o
EOF
}

rm -rf hostapd-$VERSION wpa_supplicant-$VERSION
tar xzf hostapd-$VERSION.tar.gz
tar xzf wpa_supplicant-$VERSION.tar.gz
for d in hostapd-$VERSION wpa_supplicant-$VERSION; do
  cp "$ROOT/tools/linux-port/l2_packet_zandex.c" "$d/src/l2_packet/"
done

{ common_config; cat <<'EOF'
CONFIG_NO_CTRL_IFACE=y
CONFIG_NO_RADIUS=y
CONFIG_NO_ACCOUNTING=y
CONFIG_NO_VLAN=y
CONFIG_RSN_PREAUTH=n
EOF
} > hostapd-$VERSION/hostapd/.config
make -C hostapd-$VERSION/hostapd -j"$(nproc)" hostapd V=1 > "$OUT_DIR/hostapd-build.log" 2>&1 || { tail -30 "$OUT_DIR/hostapd-build.log"; exit 1; }

{ common_config; cat <<'EOF'
CONFIG_L2_PACKET=zandex
CONFIG_NO_CONFIG_WRITE=y
CONFIG_BACKEND=file
EOF
} > wpa_supplicant-$VERSION/wpa_supplicant/.config
make -C wpa_supplicant-$VERSION/wpa_supplicant -j"$(nproc)" wpa_supplicant V=1 > "$OUT_DIR/wpas-build.log" 2>&1 || { tail -30 "$OUT_DIR/wpas-build.log"; exit 1; }

cp hostapd-$VERSION/hostapd/hostapd wpa_supplicant-$VERSION/wpa_supplicant/wpa_supplicant "$OUT_DIR/"
llvm-strip "$OUT_DIR/hostapd" "$OUT_DIR/wpa_supplicant"
ls -l "$OUT_DIR"/hostapd "$OUT_DIR"/wpa_supplicant
