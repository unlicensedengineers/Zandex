#!/bin/bash
# Widevine in Zandex's Chromium (plans/widevine.md step 5; hippo, KVM): the
# desktop (run-desktop.sh) with chrome opening /cr/widevine.html, which plays
# Shaka's angel-one stream (the page served from this machine) (Widevine, Google's test license server: the guest
# needs the internet). The CDM is this machine's Chrome's, copied into the
# profile's WidevineCdm with the hint file the component updater writes, so
# nothing is downloaded from the update service; it stays on the throwaway
# disk and is never published. Passes when the page logs "WVTEST loaded" and
# a time past 3 s with frames decoded.
#
#   CDM_DIR   the CDM's directory (/opt/google/chrome/WidevineCdm)
#   CHECK_TIMEOUT  seconds to wait for the page (600)
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
: "${PORT:=$HOME/chromium-port}" "${OUT_DIR:=$PORT/drm}" "${CDM_DIR:=/opt/google/chrome/WidevineCdm}"
[ -f "$CDM_DIR/manifest.json" ] || { echo "no CDM in $CDM_DIR (install Google Chrome, or CDM_DIR=...)" >&2; exit 2; }
version=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["version"])' "$CDM_DIR/manifest.json")
OUT="$here/cdm-shim/out-zandex" bash "$here/cdm-shim/build.sh" zandex > /dev/null

stage=$(mktemp "$HOME/drm-stage.XXXXXX.sh"); trap 'rm -f "$stage"' EXIT
cat > "$stage" <<STAGE
set -euo pipefail
bash "$here/stage.sh" "\$1"
llvm-strip -o "\$1/usr/lib/chromium/libzandex-cdm.so" "$here/cdm-shim/out-zandex/libzandex-cdm.so"
cdm="\$1/root/cr-profile/WidevineCdm/$version"
mkdir -p "\$cdm"
cp -a "$CDM_DIR/." "\$cdm/"
printf '{"Path":"/root/cr-profile/WidevineCdm/$version"}' > "\$1/root/cr-profile/WidevineCdm/latest-component-updated-widevine-cdm"
STAGE

# EME refuses file:// pages (an opaque origin): the page comes from the host
# (10.0.2.2 to the guest), an origin chrome is told to treat as secure.
port="${PAGE_PORT:-8771}"
python3 -m http.server "$port" --bind 0.0.0.0 --directory "$here/pages" > "$OUT_DIR.http.log" 2>&1 &
http=$!
trap 'rm -f "$stage"; kill $http 2>/dev/null || true' EXIT
export STAGE="$stage" OUT_DIR
export PROGRAM_ARGV='"/usr/lib/chromium/chrome","--ozone-platform=instantos","--disable-gpu","--no-sandbox","--no-zygote","--no-first-run","--user-data-dir=/root/cr-profile","--enable-logging=stderr","--autoplay-policy=no-user-gesture-required","--unsafely-treat-insecure-origin-as-secure=http://10.0.2.2:'"$port"'","http://10.0.2.2:'"$port"'/widevine.html"'
export DRIVER_CFLAGS='-DEXTRA_ENV="ZANDEX_CDM_LOG=1"'
bash "$here/run-desktop.sh" bash -c '
  for _ in $(seq 1 "${CHECK_TIMEOUT:-600}"); do
    grep -aq "WVTEST time\|WVTEST error\|WVTEST shaka error" "$OUT_DIR/serial.log" 2>/dev/null && break
    sleep 1
  done
  grep -a "WVTEST\|\[cdm-shim\]\|\[linux\]\|CdmModule\|libzandex-cdm" "$OUT_DIR/serial.log"
  grep -a -c "User process crash" "$OUT_DIR/serial.log" | sed "s/^/user process crashes: /"
  grep -aq "WVTEST loaded" "$OUT_DIR/serial.log" &&
    grep -aE "WVTEST time ([3-9]|[1-9][0-9])\.[0-9]+ decoded [1-9]" "$OUT_DIR/serial.log" > /dev/null'
