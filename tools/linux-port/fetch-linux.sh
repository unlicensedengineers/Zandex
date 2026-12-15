#!/usr/bin/env bash
# Fetches the pinned Linux source for the Linux driver layer
# (plans/linux-drivers.md) and copies the parts the modules build from into
# build/linux-src/linux-<version>: the uapi headers and each driver's sources.
#   tools/linux-port/fetch-linux.sh            (tarball cached in ~/linux-port)
#   LINUX_CACHE=dir BUILD_DIR=build ...
set -euo pipefail
VERSION=6.12.121
SHA256=7b2d2012e6ec4014dd5c4762100e110bc48ee03852ca687afde8a21e85d62608
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
CACHE=${LINUX_CACHE:-$HOME/linux-port}
BUILD_DIR=${BUILD_DIR:-$ROOT/build}
DEST=$BUILD_DIR/linux-src/linux-$VERSION
TARBALL=$CACHE/linux-$VERSION.tar.xz

# What the modules use; add a driver's files here.
PATHS=(
    include/uapi
    drivers/net/ethernet/realtek/8139too.c
    drivers/net/ethernet/realtek/8139cp.c
    drivers/net/ethernet/intel/e100.c
    drivers/net/ethernet/intel/e1000
    drivers/net/ethernet/dec/tulip
    drivers/net/ethernet/8390/ne2k-pci.c
    drivers/net/ethernet/8390/8390.c
    drivers/net/ethernet/8390/lib8390.c
    drivers/net/ethernet/8390/8390.h
    drivers/net/ethernet/broadcom/tg3.c
    drivers/net/ethernet/broadcom/tg3.h
    drivers/net/ethernet/atheros/alx
    drivers/net/mdio.c
    drivers/net/ethernet/atheros/atl1c
    drivers/net/wireless/virtual/mac80211_hwsim.c
    drivers/net/wireless/virtual/mac80211_hwsim.h
    net/wireless
    net/mac80211
    include/net/cfg80211.h
    include/net/mac80211.h
    include/net/ieee80211_radiotap.h
    include/net/regulatory.h
    include/net/fq.h
    include/net/fq_impl.h
    include/net/codel.h
    include/net/codel_impl.h
    include/net/dropreason.h
    include/net/dropreason-core.h
    include/linux/ieee80211.h
    include/crypto/aes.h
    include/crypto/utils.h
    include/linux/rbtree.h
    include/linux/rfkill.h
    include/linux/debugfs.h
    include/linux/units.h
    include/linux/average.h
    include/linux/rhashtable.h
    include/linux/rhashtable-types.h
    include/linux/list_nulls.h
    include/linux/poison.h
    include/linux/jhash.h
    include/linux/unaligned/packed_struct.h
    lib/rhashtable.c
    include/linux/acpi_amd_wbrf.h
    include/net/dsfield.h
    include/linux/gcd.h
    lib/math/gcd.c
    include/net/cfg80211-wext.h
    include/linux/rbtree_types.h
    include/linux/rbtree_augmented.h
    lib/rbtree.c
    lib/crypto/aes.c
    lib/crypto/utils.c
    lib/crypto/arc4.c
    include/crypto/arc4.h
    include/net/netlink.h
    include/net/genetlink.h
    lib/nlattr.c
    drivers/net/phy
    include/linux/linkmode.h
    include/linux/brcmphy.h
    include/linux/phy_led_triggers.h
    include/linux/phylib_stubs.h
    include/linux/micrel_phy.h
    include/linux/marvell_phy.h
    include/linux/of_mdio.h
    include/linux/sfp.h
    include/linux/mdio
    include/linux/mii_timestamper.h
    include/net/eee.h
    include/linux/phy_fixed.h
    include/net/selftests.h
    include/linux/usb.h
    include/linux/usb
    drivers/net/usb
    drivers/net/ethernet/intel/ixgbe
    drivers/net/ethernet/aquantia/atlantic
    drivers/net/ethernet/marvell/sky2.c
    drivers/net/ethernet/marvell/sky2.h
    drivers/net/ethernet/broadcom/bnx2.c
    drivers/net/ethernet/broadcom/bnx2.h
    drivers/net/ethernet/broadcom/bnx2_fw.h
    include/linux/timecounter.h
    kernel/time/timecounter.c
    include/scsi/fc
    drivers/net/phy/mdio_devres.c
)
# Linux's own kernel headers the layer includes from its wrappers of the same
# name, kept apart under include/real so they never shadow the layer's.
REAL=(
    include/linux/netlink.h
    include/linux/pci_ids.h
    include/linux/phy.h
    include/linux/mii.h
    include/linux/mdio.h
    include/linux/ethtool_netlink.h
    include/linux/rfkill.h
    include/linux/usb/ch9.h
    include/linux/usb/cdc.h
    include/linux/phylink.h
)

mkdir -p "$CACHE"
if [ ! -f "$TARBALL" ]; then
    curl -fL "https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-$VERSION.tar.xz" -o "$TARBALL.part"
    mv "$TARBALL.part" "$TARBALL"
fi
echo "$SHA256  $TARBALL" | sha256sum -c -
SRC=$CACHE/linux-$VERSION
if [ ! -d "$SRC" ]; then
    tar -xf "$TARBALL" -C "$CACHE"
fi
mkdir -p "$DEST"
for p in "${PATHS[@]}"; do
    mkdir -p "$DEST/$(dirname "$p")"
    cp -a "$SRC/$p" "$DEST/$(dirname "$p")/"
done
for p in "${REAL[@]}"; do
    mkdir -p "$(dirname "$DEST/include/real/${p#include/}")"
    cp -a "$SRC/$p" "$DEST/include/real/${p#include/}"
done
echo "Linux $VERSION sources in $DEST"
