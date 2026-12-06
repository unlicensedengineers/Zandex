#!/usr/bin/env bash
# YouTube with sound in Chromium (Git Bash on Windows; QEMU with WHPX), on this
# PC's own connection: YouTube asks hippo's datacenter address for an
# attestation no browser there passes, so the hippo run (run-youtube.sh) only
# reaches error 5. Boots build/iboot.iso with an empty ext4 root whose
# /autorun.sh (youtube-win/autorun.sh) installs chromium from the real Store
# and opens pages/youtube.html, served by Windows' Python as
# http://10.0.2.2:PORT; an HDA codec is recorded into build/youtube-check/
# capture.wav and youtube_check.py drives and checks it over QMP.
#   YT_VIDEO (embeddable; Big Buck Bunny), YT_START (s), QEMU_SMP (4),
#   QEMU_MEM (4G), QEMU_DISPLAY (none), CHECK_TIMEOUT (s, 2400)
set -uo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="$ROOT/build/youtube-check"
QMP_PORT="${QMP_PORT:-45481}" HTTP_PORT="${HTTP_PORT:-8731}"
YT_VIDEO="${YT_VIDEO:-aqz-KE-bpKQ}" YT_START="${YT_START:-60}"
mkdir -p "$OUT"
[ -f "$ROOT/build/iboot.iso" ] || { echo "missing build/iboot.iso" >&2; exit 2; }
URL="http://10.0.2.2:$HTTP_PORT/youtube.html?v=$YT_VIDEO&start=$YT_START"

MSYS_NO_PATHCONV=1 wsl -e bash -c '
set -e
cd /mnt/d/projects/InstantOS
w=$(mktemp -d ~/youtube-check.XXXXXX); trap "rm -rf $w" EXIT
mkdir -p $w/stage/ytcheck $w/stage/tmp $w/stage/root $w/stage/usr $w/stage/Apps
cp tools/chromium-port/youtube-win/autorun.sh $w/stage/autorun.sh
printf "%s\n" "'"$URL"'" > $w/stage/ytcheck/url
truncate -s 3072M $w/disk.img
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d $w/stage $w/disk.img
mkdir -p build/youtube-check; cp $w/disk.img build/youtube-check/youtube-check.img
' || exit 1

cd "$OUT"
rm -f serial.log capture.wav yt-*.ppm
cp "$ROOT/build/iboot.iso" iboot.iso
python.exe -m http.server "$HTTP_PORT" --bind 127.0.0.1 --directory "$(cygpath -w "$ROOT/tools/chromium-port/pages")" \
  > http.log 2>&1 &
http=$!
OUT_DIR="$(cygpath -w "$OUT")" QMP="tcp:127.0.0.1:$QMP_PORT" START_MARKER=YTCHECK_GO START_TIMEOUT=1500 \
  QUIT_AT_END=1 YT_VIDEO="$YT_VIDEO" YT_START="$YT_START" \
  python.exe "$(cygpath -w "$ROOT/tools/chromium-port/youtube_check.py")" > check.out 2>&1 &
check=$!
WAV="$(cygpath -w "$OUT/capture.wav")"
QEMU_DISPLAY="${QEMU_DISPLAY:-none}" QEMU_SMP="${QEMU_SMP:-4}" QEMU_MEM="${QEMU_MEM:-4G}" STOP_MARKER=YTCHECK_NEVER \
QEMU_EXTRA="-device virtio-net-pci,disable-legacy=on,disable-modern=off,netdev=net0 -netdev user,id=net0 -fw_cfg name=opt/instantos/autologin,string=root -qmp tcp:127.0.0.1:$QMP_PORT,server,nowait -device ich9-intel-hda,msi=on -device hda-output,audiodev=snd0 -audiodev wav,id=snd0,path=$WAV,out.frequency=48000,timer-period=2000" \
  bash "$ROOT/tools/gcc-selfhost/run-image-win.sh" iboot.iso youtube-check.img serial.log YTCHECK_NEVER_DONE \
    "${CHECK_TIMEOUT:-2400}" > runner.out 2>&1
wait $check; status=$?
kill $http 2>/dev/null
cat check.out
grep -a "YTCHECK\|yt: \(ready\|error\|state\)\|audio.manager\] stream" serial.log | head -30 | cut -c1-200
exit $status
