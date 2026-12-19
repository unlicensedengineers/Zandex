#!/bin/bash
# Boots the desktop with Electron running the hello app (hello/) and checks it
# (hello_check.py): tools/chromium-port/run-desktop.sh with this port's disk.
#   run-hello.sh           OUT_DIR (~/chromium-port/electron-hello), SKIP_STAGE=1, QEMU_*
#   ELECTRON_FLAGS         more flags, C strings separated by commas
here="$(cd "$(dirname "$0")" && pwd)"
export OUT_DIR="${OUT_DIR:-$HOME/chromium-port/electron-hello}" STAGE="$here/stage.sh"
export PROGRAM_ARGV='"/usr/lib/electron/electron","--ozone-platform=instantos","--no-sandbox","--no-zygote","--disable-gpu","--enable-logging=stderr"'"${ELECTRON_FLAGS:+,$ELECTRON_FLAGS}"',"/usr/lib/electron-hello"'
export DRIVER_CFLAGS="${DRIVER_CFLAGS:--DEXTRA_ENV=\"FONTCONFIG_FILE=/usr/lib/electron/etc/fonts/fonts.conf\"}"
exec bash "$here/../chromium-port/run-desktop.sh" python3 "$here/hello_check.py"
