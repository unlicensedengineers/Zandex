#!/bin/bash
# Boots the desktop with the Vesktop bundle (stage-vesktop.sh: /Apps/Vesktop as
# the Store installs it) and runs vesktop_check.py: it reaches discord.com
# over QEMU's user network, so it needs the internet.
#   run-vesktop.sh       OUT_DIR (~/chromium-port/vesktop), SKIP_STAGE=1, VESKTOP_FLAGS, QEMU_*
here="$(cd "$(dirname "$0")" && pwd)"
export PATH="/usr/lib/llvm-20/bin:$PATH"
export OUT_DIR="${OUT_DIR:-$HOME/chromium-port/vesktop}" STAGE="$here/stage-vesktop.sh" DISK_MB="${DISK_MB:-2048}"
export PROGRAM_ARGV='"/Apps/Vesktop/vesktop.app","--enable-logging=stderr"'"${VESKTOP_FLAGS:+,$VESKTOP_FLAGS}"
exec bash "$here/../chromium-port/run-desktop.sh" python3 "$here/vesktop_check.py"
