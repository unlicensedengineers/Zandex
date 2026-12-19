#!/bin/bash
# Boots the desktop with the Code - OSS bundle (stage-vscode.sh: /Apps/Code as
# the Store installs it) opening /root/project, and runs vscode_check.py.
#   run-vscode.sh        OUT_DIR (~/chromium-port/vscode), SKIP_STAGE=1, CODE_FLAGS, QEMU_*
here="$(cd "$(dirname "$0")" && pwd)"
export PATH="/usr/lib/llvm-20/bin:$PATH"
export OUT_DIR="${OUT_DIR:-$HOME/chromium-port/vscode}" STAGE="$here/stage-vscode.sh" DISK_MB="${DISK_MB:-4096}"
export PROGRAM_ARGV='"/Apps/Code/code.app","--enable-logging=stderr","--verbose"'"${CODE_FLAGS:+,$CODE_FLAGS}"',"/root/project"'
exec bash "$here/../chromium-port/run-desktop.sh" python3 "$here/vscode_check.py"
