#!/bin/bash
# Ladybird's sound (audio plan step 8): run-desktop.sh with an HDA codec whose
# output QEMU records into a WAV, and sound_drive.py clicking a page's buttons
# that play a WAV, an Ogg/Opus and an MP3 (paused part way) and a Web Audio
# oscillator. Once the browser is closed the guest restarts, QEMU exits by itself
# (which writes the WAV's header) and the capture is checked: each sound at its
# frequency, level and length. Passes only with "[lbsound] SCORE ... fail=0".
#
#   PORT     the work directory; ~/ladybird      OUT_DIR  default $PORT/sound
#   SKIP_STAGE=1  the disk of the last run       QEMU_ACCEL  kvm (never tcg: far too slow)
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
: "${PORT:=$HOME/ladybird}" "${OUT_DIR:=$PORT/sound}"
export PORT OUT_DIR LB_PORT="${LB_PORT:-18191}" DRIVER_CFLAGS="-DSOUND=1"
mkdir -p "$OUT_DIR"
case "$OUT_DIR" in
  *[\ ,]*) echo "run-sound-suite.sh: OUT_DIR must not contain spaces or commas (QEMU's -audiodev path)" >&2; exit 2 ;;
esac
rm -f "$OUT_DIR/capture.wav"
# The audio timer every 2 ms, as tools/run-audio-suite.sh has it; the trace shows
# QEMU dropping its codec's buffer on a host stall (a gap that is not the guest's).
export QEMU_EXTRA_ARGS="-device ich9-intel-hda,msi=on -device hda-output,audiodev=snd0
  -audiodev wav,id=snd0,path=$OUT_DIR/capture.wav,out.frequency=48000,timer-period=2000
  -action shutdown=poweroff -trace hda_audio_overrun ${QEMU_EXTRA_ARGS:-}"
URL="http://10.0.2.2:$LB_PORT/sound.html" exec bash "$here/run-desktop.sh" python3 "$here/sound_drive.py"
