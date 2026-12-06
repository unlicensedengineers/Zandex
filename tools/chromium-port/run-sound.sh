#!/bin/bash
# Chromium's sound (on hippo, KVM): makes the test media (ffmpeg on the host),
# boots the desktop with chrome on pages/sound.html, an HDA codec recorded by
# QEMU into OUT_DIR/capture.wav, and checks the recording (sound_check.py).
# PORT, OUT_DIR (~/chromium-port/sound-run), WAIT (seconds, 120) as run-desktop.sh.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../.." && pwd)"
: "${PORT:=$HOME/chromium-port}" "${OUT_DIR:=$PORT/sound-run}"
export OUT_DIR WAIT="${WAIT:-120}" STEP="${STEP:-30}" DISK_MB="${DISK_MB:-4096}"
media="$here/pages/media"
if [ ! -f "$media/tone880.mp4" ]; then
  mkdir -p "$media"
  ffmpeg -loglevel error -y -f lavfi -i testsrc=size=320x240:rate=30:duration=3 \
    -f lavfi -i sine=frequency=880:duration=3:sample_rate=48000 -ac 2 \
    -c:v libx264 -profile:v high -pix_fmt yuv420p -c:a aac -b:a 128k -shortest "$media/tone880.mp4"
  ffmpeg -loglevel error -y -f lavfi -i sine=frequency=660:duration=2:sample_rate=44100 -ac 2 \
    -c:a libmp3lame -b:a 128k "$media/tone660.mp3"
fi
mkdir -p "$OUT_DIR"; rm -f "$OUT_DIR/capture.wav"
export QEMU_EXTRA_ARGS="-mem-prealloc -device ich9-intel-hda,msi=on -device hda-output,audiodev=snd0 -audiodev wav,id=snd0,path=$OUT_DIR/capture.wav,out.frequency=48000,timer-period=2000"
export PROGRAM_ARGV='"/usr/lib/chromium/chrome","--ozone-platform=instantos","--in-process-gpu","--disable-gpu","--no-sandbox","--no-zygote","--enable-logging=stderr","--no-first-run","--no-default-browser-check","--password-store=basic","--autoplay-policy=no-user-gesture-required","--user-data-dir=/root/.config/chromium","file:///cr/sound.html"'
bash "$here/run-desktop.sh" python3 "$here/shot_probe.py" || true
grep -a "sound: \|audio.manager\|instantos audio" "$OUT_DIR/serial.log" | cut -c1-200 || true
python3 "$here/sound_check.py" "$OUT_DIR/capture.wav"
