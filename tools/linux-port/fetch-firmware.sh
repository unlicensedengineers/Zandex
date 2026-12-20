#!/usr/bin/env bash
# Firmware for the Linux drivers in the image (plans/linux-ethernet.md):
# only the files a shipped driver can request, from a pinned linux-firmware
# release, each checked by SHA-256, with the licence that lets us ship it.
# Puts them in build/firmware/<path>; CMake bundles that as /System/Firmware.
#   tools/linux-port/fetch-firmware.sh      (BUILD_DIR=build)
set -euo pipefail
cd "$(dirname "$0")/../.."
TAG=20261124
URL="https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain"
# kernel.org's official mirror: git.kernel.org answers automated clients with
# 503 now and then (CI). Every file is checked by its SHA-256 either way.
MIRROR="https://gitlab.com/kernel-firmware/linux-firmware/-/raw"
OUT="${BUILD_DIR:-build}/firmware"

# path  sha256  (the driver that requests it)
FILES=(
    "tigon/tg3.bin 8c2d7ba213e319b88d047fbaa218c9e5d974c8ec1931865580aa120aa59541fa"        # tg3: 5701 A0
    "tigon/tg3_tso.bin 519197f0b5431733845b9542c5d94972639c6b9475a3091e06aabb0491c8a8ea"    # tg3: TSO on 5703/5704
    "tigon/tg3_tso5.bin bbe0b8b8e5d53dae4f56675aacbb88f01b473ed7978bcc8b192ecdf39b60ba03"   # tg3: TSO on 5705/5787 ...
    "tigon/tg357766.bin 7b99e2110443767f0dd7d18b7db28370f7b3c46ed0701eeceec70a9e72db117b"   # tg3: 57766 (Apple)
    "LICENSES/LICENCE.tigon a255d4a90c457bbc840a839d009fe57765ed85223965a2e4e5ecb83b348e5ec8"
    "rtl_nic/rtl8153a-2.fw 7d4f422ec0e8141576c1b486fe6b7c6ce8ec9ea1f650815fd4058878c038366d"   # r8152: RTL8153A
    "rtl_nic/rtl8153a-3.fw c7099a1b0fc80e02ff7276aacbb08b5771e2f5c763fb76a7a8df3a89d58d8208"
    "rtl_nic/rtl8153a-4.fw 99a05414fc0ae3b99a453d73b5cae90bfa6d371320f78011fc58cb03a33e2a09"
    "rtl_nic/rtl8153b-2.fw 137c9c752e8648ecfcf3b74ffc7d675c098145c222e2969721e6257af31716bc"   # r8152: RTL8153B
    "rtl_nic/rtl8153c-1.fw bbe5f74bd2625b71c9a70e0588472ef670b5eeb65f83b1202cd25b3381720a3f"   # r8152: RTL8153C
    "rtl_nic/rtl8156a-2.fw 7b50f4a307bde7b3f384935537c4d9705457fa42613eb0003ffbc4e19461a1e0"   # r8152: RTL8156 (2.5G)
    "rtl_nic/rtl8156b-2.fw 5a3b21e27305876af8eac4b9bd11a821487b338e4ac1b58b8be8d23467d3f91f"   # r8152: RTL8156B
    "bnx2/bnx2-mips-06-6.2.3.fw b3daef88cac7a7f402a3e11903c64424b8f43292fc3aa2f944943abb1db330ea"     # bnx2: 5706/5708
    "bnx2/bnx2-rv2p-06-6.0.15.fw 2fb6c7c6be499723034fa60282b119dd5360b959c40e3f04f320280f882b7a26"
    "bnx2/bnx2-mips-09-6.2.1b.fw 88a0da6d4b22bc3011e9e08e35f1746e44a0fff910f33f371477983b3a115b47"    # bnx2: 5709/5716
    "bnx2/bnx2-rv2p-09ax-6.0.17.fw 755180090f86fdb761de10d28e5fc8e9f4cb7a06e26746881d72b4581dcee6d7"
    "bnx2/bnx2-rv2p-09-6.0.17.fw af6d824a6cb017e6b642844b0345f1ae01a6190587bcca6a8f4018f513effb74"
    "LICENSES/LICENCE.bnx2 bf1cb89140fe7e138fec229b26fa45d2fb46f416ab559916c6e56c0224df2e8e"
    "LICENSES/LICENSE.r8169 f9689ba2640d61e7b4527ad84cbfa6a9f0ec11484e2c9f6b5500197e22c27ecd"  # rtl_nic's (WHENCE)
)

mkdir -p "$OUT"
for entry in "${FILES[@]}"; do
    set -- $entry
    path=$1 sum=$2 dst="$OUT/$1"
    if [ -f "$dst" ] && echo "$sum  $dst" | sha256sum -c --status; then continue; fi
    mkdir -p "$(dirname "$dst")"
    ok=0
    for try in 1 2 3; do
        if curl -fsSL --retry 2 "$URL/$path?h=$TAG" -o "$dst.part" ||
           curl -fsSL --retry 2 "$MIRROR/$TAG/$path" -o "$dst.part"; then ok=1; break; fi
        sleep $((try * 5))
    done
    if [ $ok = 0 ]; then echo "fetch-firmware: could not download $path" >&2; exit 1; fi
    if ! echo "$sum  $dst.part" | sha256sum -c --status; then
        echo "fetch-firmware: $path does not match its checksum" >&2
        rm -f "$dst.part"; exit 1
    fi
    mv "$dst.part" "$dst"
done
echo "linux-firmware $TAG: ${#FILES[@]} files in $OUT"
