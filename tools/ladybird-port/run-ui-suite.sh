#!/bin/bash
# The Ladybird desktop suite: run-desktop.sh with drive.py working the browser.
# Passes only with "[lbdrive] SCORE ... fail=0".
here="$(cd "$(dirname "$0")" && pwd)"
export LB_PORT="${LB_PORT:-18190}"
URL="http://10.0.2.2:$LB_PORT/a.html" exec bash "$here/run-desktop.sh" python3 "$here/drive.py"
