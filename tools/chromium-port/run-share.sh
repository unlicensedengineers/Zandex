#!/bin/bash
# Screen sharing in Chromium (on hippo, KVM): boots the desktop with chrome on
# pages/share.html and drives it (share_check.py): getDisplayMedia, InstantOS's
# question, frames of the screen, Stop from the taskbar.
# PORT, OUT_DIR (~/chromium-port/share-run), SKIP_STAGE as run-desktop.sh.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
: "${PORT:=$HOME/chromium-port}" "${OUT_DIR:=$PORT/share-run}"
export OUT_DIR DISK_MB="${DISK_MB:-4096}"
mkdir -p "$OUT_DIR"
export PROGRAM_ARGV='"/usr/lib/chromium/chrome","--ozone-platform=instantos","--disable-gpu","--no-sandbox","--no-zygote","--enable-logging=stderr","--no-first-run","--no-default-browser-check","--password-store=basic","--auto-select-desktop-capture-source=Entire screen","--user-data-dir=/root/.config/chromium","file:///cr/share.html"'
bash "$here/run-desktop.sh" python3 "$here/share_check.py"
