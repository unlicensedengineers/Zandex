#!/bin/bash
# YouTube with sound in chrome (on hippo, KVM; loads the real site): serves
# pages/ to the guest as http://10.0.2.2:PORT (an embed needs an http origin),
# boots the desktop with chrome on pages/youtube.html, an HDA codec recorded
# by QEMU into OUT_DIR/capture.wav, and runs youtube_check.py.
# PORT, OUT_DIR (~/chromium-port/youtube-run), YT_VIDEO (embeddable; Big Buck
# Bunny by default) and YT_START (seconds into it), CHROME_FLAGS (more
# flags, as "--a","--b"), SKIP_STAGE as run-desktop.sh.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
: "${PORT:=$HOME/chromium-port}" "${OUT_DIR:=$PORT/youtube-run}" "${HTTP_PORT:=8731}" "${YT_VIDEO:=aqz-KE-bpKQ}" "${YT_START:=60}"
export OUT_DIR YT_VIDEO YT_START DISK_MB="${DISK_MB:-4096}" QEMU_MEM="${QEMU_MEM:-6G}" QEMU_TIMEOUT="${QEMU_TIMEOUT:-1200}"
mkdir -p "$OUT_DIR"; rm -f "$OUT_DIR/capture.wav"
python3 -m http.server "$HTTP_PORT" --bind 127.0.0.1 --directory "$here/pages" > "$OUT_DIR/http.log" 2>&1 &
http=$!
trap 'kill $http 2>/dev/null || true' EXIT
export QEMU_EXTRA_ARGS="-mem-prealloc -device ich9-intel-hda,msi=on -device hda-output,audiodev=snd0 -audiodev wav,id=snd0,path=$OUT_DIR/capture.wav,out.frequency=48000,timer-period=2000"
export PROGRAM_ARGV='"/usr/lib/chromium/chrome","--ozone-platform=instantos","--use-gl=egl","--no-sandbox","--no-zygote","--enable-logging=stderr","--no-first-run","--no-default-browser-check","--password-store=basic","--autoplay-policy=no-user-gesture-required","--user-data-dir=/root/.config/chromium",'"${CHROME_FLAGS:+$CHROME_FLAGS,}"'"http://10.0.2.2:'"$HTTP_PORT"'/youtube.html?v='"$YT_VIDEO"'&start='"$YT_START"'"'
status=0
bash "$here/run-desktop.sh" python3 "$here/youtube_check.py" || status=$?
grep -a "audio.manager\] stream\|yt: \(ready\|error\|state\)\|MediaSource\|media::\|decoder" "$OUT_DIR/serial.log" | head -40 | cut -c1-200 || true
exit $status
