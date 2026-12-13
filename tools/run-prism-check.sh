#!/usr/bin/env bash
# Prism Launcher on Zandex (plans/prism.md steps 3-4), on hippo with KVM: the
# desktop image (ISO=, default build/iboot.iso) and a disk with Qt (the stage of
# tools/build-qt.sh), Prism (tools/build-prism.sh) and OpenJDK 21 in
# /usr/lib/jvm/java-21, as the Store items would install them.
# tools/prism-port/check.py drives the window over QMP. Passes only with
# "[prism-check] SCORE ... fail=0".
#   PRISM_LAUNCH=1.21.4|26.4: step 4 instead. The disk also has OpenJDK 25,
#   LWJGL's natives for Zandex (/usr/lib/lwjgl/V) and JNA's (/usr/lib/jna/V),
#   Prism already set up (its wizard down to the account page) and an instance
#   of that version; Prism starts with --launch, and without an account its
#   own way is the demo ("No Accounts": No, "Play demo?": Play Demo, a name).
#   The game's log comes through as "PRISMCHECK mc: ...".
#   PRISM_FABRIC=1 (with PRISM_LAUNCH=1.x): the instance has Fabric Loader (the
#   newest stable one for that version, from meta.fabricmc.net) and Fabric API
#   from Modrinth in its mods folder; the game must load it.
#   PRISM_FROM=items: Qt and Prism as the Store items install them
#   (tools/prism-port/make-items.sh: build/qt6 over /usr, Prism the app
#   /Apps/PrismLauncher, started by its prismlauncher.app). PRISM_FROM=store
#   (with PRISM_LAUNCH): nothing of Qt, Prism, Java, LWJGL or JNA on the disk;
#   the autorun first runs `store install prismlauncher` from the real Store.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
QT_PORT="${QT_PORT:-$HOME/qt-port}"
PRISM_PORT="${PRISM_PORT:-$HOME/prism-port}"
OUT="${OUT_DIR:-$HOME/prism-check}"
ISO="${ISO:-$ROOT/build/iboot.iso}"
MLIBC_ROOT="${MLIBC_ROOT:-$ROOT/build/mlibc-root}"
JDK="${JDK:-$HOME/jdk-port/build/images/jdk}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
[ -f "$ISO" ] || { echo "missing $ISO" >&2; exit 2; }
FROM="${PRISM_FROM:-build}"
case "$FROM" in
  build) [ -x "$PRISM_PORT/stage/usr/bin/prismlauncher" ] || { echo "no Prism (tools/build-prism.sh)" >&2; exit 2; } ;;
  items) [ -f "$ROOT/build/prismlauncher/item/meta" ] && [ -f "$ROOT/build/qt6/item/meta" ] ||
           { echo "no items (tools/prism-port/make-items.sh)" >&2; exit 2; } ;;
  store) [ -n "${PRISM_LAUNCH:-}" ] || { echo "PRISM_FROM=store needs PRISM_LAUNCH" >&2; exit 2; } ;;
  *) echo "PRISM_FROM is build, items or store" >&2; exit 2 ;;
esac
[ -x "$JDK/bin/java" ] || { echo "no JDK at $JDK (tools/build-jdk.sh)" >&2; exit 2; }
mkdir -p "$OUT"

w=$(mktemp -d "$HOME/prism-check.XXXXXX"); trap 'rm -rf "$w"' EXIT
# REUSE_DISK=1: boot the disk of the last run again (Prism set up, its
# instance there): only the start and the list are checked.
if [ "${REUSE_DISK:-0}" = 1 ]; then
  [ -f "$OUT/prism-check.img" ] || { echo "no $OUT/prism-check.img" >&2; exit 2; }
  # login renamed the autorun once it ran: put it back.
  debugfs -w -R "ln /autorun.old /autorun.sh" "$OUT/prism-check.img" >/dev/null 2>&1 || true
  debugfs -w -R "unlink /autorun.old" "$OUT/prism-check.img" >/dev/null 2>&1 || true
  PRISM_AGAIN=1 exec timeout "${CHECK_TIMEOUT:-1200}" python3 "$ROOT/tools/prism-port/check.py" --iso "$ISO" --disk "$OUT/prism-check.img" --out "$OUT"
fi
s="$w/stage"
mkdir -p "$s/usr/bin" "$s/usr/lib/jvm" "$s/tmp" "$s/root"
prism=prismlauncher
if [ "$FROM" = build ]; then
  cp -a "$QT_PORT/stage/usr/lib/." "$s/usr/lib/"
  rm -rf "$s/usr/lib/cmake" "$s/usr/lib/pkgconfig" "$s/usr/lib/qt6/mkspecs" "$s/usr/lib/qt6/modules" \
    "$s/usr/lib/qt6/metatypes" "$s"/usr/lib/*.prl "$s"/usr/lib/*.a
  find "$s/usr/lib" -name "*.so*" -type f -exec llvm-strip --strip-unneeded {} +
  cp -a "$PRISM_PORT/stage/usr/." "$s/usr/"
  llvm-strip "$s/usr/bin/prismlauncher"
elif [ "$FROM" = items ]; then
  cp -a "$ROOT/build/qt6/item/files/." "$s/usr/"
  mkdir -p "$s/Apps"; cp -a "$ROOT/build/prismlauncher/item/files/PrismLauncher" "$s/Apps/"
  prism=/Apps/PrismLauncher/prismlauncher.app
else
  # (an installed system's root has /Apps; without it /Apps is the image's, read-only)
  mkdir -p "$s/Apps"
  prism=/Apps/PrismLauncher/prismlauncher.app
fi
if [ "$FROM" != store ]; then
  for f in libc++.so.1 libc++abi.so.1 libunwind.so.1; do llvm-strip -o "$s/usr/lib/$f" "$MLIBC_ROOT/lib/$f"; done
  cp -a "$JDK" "$s/usr/lib/jvm/java-21"
  rm -rf "$s/usr/lib/jvm/java-21/jmods" "$s/usr/lib/jvm/java-21/lib/src.zip"
fi
# PRISM_STAGE=DIR: more files for the disk (DIR's tree over its root).
[ -z "${PRISM_STAGE:-}" ] || cp -a "$PRISM_STAGE/." "$s/"
size=4G
if [ -n "${PRISM_LAUNCH:-}" ]; then
  if [ "$FROM" != store ]; then
    LWJGL_OUT="${LWJGL_OUT:-$HOME/lwjgl-port/out}" JDK25="${JDK25:-$HOME/jdk25-port/build/images/jdk}"
    [ -x "$JDK25/bin/java" ] || { echo "no JDK 25 at $JDK25" >&2; exit 2; }
    cp -a "$JDK25" "$s/usr/lib/jvm/java-25"
    rm -rf "$s/usr/lib/jvm/java-25/jmods" "$s/usr/lib/jvm/java-25/lib/src.zip"
    for v in 3.3.3 3.4.3; do
      [ -f "$LWJGL_OUT/$v/liblwjgl.so" ] || { echo "no LWJGL $v natives (tools/build-lwjgl.sh)" >&2; exit 2; }
      mkdir -p "$s/usr/lib/lwjgl/$v"; cp "$LWJGL_OUT/$v"/*.so* "$LWJGL_OUT/deps"/*.so "$s/usr/lib/lwjgl/$v/"
    done
    mkdir -p "$s/usr/lib/jna"; cp -a "$LWJGL_OUT/jna/." "$s/usr/lib/jna/"
  fi
  case "$PRISM_LAUNCH" in 1.*) lw=3.3.3 ;; *) lw=3.4.3-mojang ;; esac
  id="mc$PRISM_LAUNCH"; pl=/root/.local/share/PrismLauncher; d="$s$pl"
  mkdir -p "$d/instances/$id/minecraft"
  cat > "$d/prismlauncher.cfg" <<CFG
[General]
ApplicationTheme=system
AutomaticJavaDownload=false
AutomaticJavaSwitch=true
ConfigVersion=1.3
IconTheme=flat
JavaPath=/usr/lib/jvm/java-21/bin/java
Language=en_US
LastHostname=zandex
MaxMemAlloc=2048
MinMemAlloc=512
SelectedInstance=$id
UserAskedAboutAutomaticJavaDownload=true
CFG
  printf '[General]\nConfigVersion=1.3\nInstanceType=OneSix\niconKey=default\nname=%s\n' "$PRISM_LAUNCH" > "$d/instances/$id/instance.cfg"
  fabric=""
  if [ -n "${PRISM_FABRIC:-}" ]; then
    loader=$(curl -fsS "https://meta.fabricmc.net/v2/versions/loader/$PRISM_LAUNCH" |
      python3 -c 'import json,sys; print(next(v["loader"]["version"] for v in json.load(sys.stdin) if v["loader"]["stable"]))')
    url=$(curl -fsS -G "https://api.modrinth.com/v2/project/fabric-api/version" \
      --data-urlencode "game_versions=[\"$PRISM_LAUNCH\"]" --data-urlencode 'loaders=["fabric"]' |
      python3 -c 'import json,sys; print(json.load(sys.stdin)[0]["files"][0]["url"])')
    [ -n "$loader" ] && [ -n "$url" ] || { echo "no Fabric for $PRISM_LAUNCH" >&2; exit 2; }
    mkdir -p "$d/instances/$id/minecraft/mods"
    curl -fsSL -o "$d/instances/$id/minecraft/mods/${url##*/}" "$url"
    echo "Fabric Loader $loader, ${url##*/}"
    fabric=",
        { \"uid\": \"net.fabricmc.intermediary\", \"version\": \"$PRISM_LAUNCH\", \"dependencyOnly\": true },
        { \"uid\": \"net.fabricmc.fabric-loader\", \"version\": \"$loader\" }"
  fi
  cat > "$d/instances/$id/mmc-pack.json" <<PACK
{
    "components": [
        { "uid": "org.lwjgl3", "version": "$lw", "dependencyOnly": true },
        { "uid": "net.minecraft", "version": "$PRISM_LAUNCH", "important": true }$fabric
    ],
    "formatVersion": 1
}
PACK
  cat > "$s/autorun.sh" <<EOF
exec > /autorun.log 2>&1
export LD_LIBRARY_PATH=/usr/lib HOME=/root PATH=/usr/bin:/bin LANG=en_US.UTF-8   # as a session has it
echo "PRISMCHECK start" > /dev/console
start=\$(date +%s)
log=$pl/instances/$id/minecraft/logs/latest.log
if [ "$FROM" = store ]; then
  { store refresh && store install prismlauncher; } 2>&1 | tee /store.log | sed -u 's/^/PRISMCHECK store: /' > /dev/console
  echo "PRISMCHECK store exit \${PIPESTATUS[0]} after \$(( \$(date +%s) - start )) s" > /dev/console
fi
(while [ ! -f "\$log" ]; do sleep 2; done
 tail -n +1 -F "\$log" 2>/dev/null |
   grep -a --line-buffered -E 'Backend library|OpenAL initialized|Sound engine|atlas/blocks|Setting user|Loading [0-9]+ mods|- fabric(-api|loader) |Exception|ERROR|FATAL|Stopping|crash' |
   sed -u 's/^/PRISMCHECK mc: /' > /dev/console) &
$prism --launch $id 2>&1 | tee /prism.log |
  grep -a --line-buffered -E 'Prism Launcher|Zandex|LWJGL|Java|java|Critical|Fatal|rror|aunch' |
  sed -u 's/^/PRISMCHECK log: /' > /dev/console
echo "PRISMCHECK exit \${PIPESTATUS[0]} after \$(( \$(date +%s) - start )) s" > /dev/console
EOF
  size=12G
else
cat > "$s/autorun.sh" <<'EOF'
exec > /autorun.log 2>&1
export LD_LIBRARY_PATH=/usr/lib HOME=/root PATH=/usr/bin:/bin LANG=en_US.UTF-8   # as a session has it
echo "PRISMCHECK start" > /dev/console
start=$(date +%s)
# Report the first instance Prism finishes making (out of its .tmp staging
# folder) and what it downloaded for it.
(d=/root/.local/share/PrismLauncher
 while sleep 5; do
   for i in "$d"/instances/*/mmc-pack.json; do
     [ -f "$i" ] || continue
     n=$(basename "$(dirname "$i")")
     echo "PRISMCHECK instance $n after $(( $(date +%s) - start )) s: libraries $(du -sm "$d/libraries" 2>/dev/null | cut -f1) MiB, assets $(find "$d/assets/objects" -type f 2>/dev/null | wc -l) files" > /dev/console
     exit 0
   done
 done) &
prismlauncher 2>&1 | tee /prism.log |
  grep -a --line-buffered -E 'Prism Launcher|Qt [0-9]|Java|java|Warning|Critical|Fatal|error|Error|instance|Instance|Download|download' |
  sed -u 's/^/PRISMCHECK log: /' > /dev/console
echo "PRISMCHECK exit ${PIPESTATUS[0]} after $(( $(date +%s) - start )) s" > /dev/console
EOF
fi
# PRISM_ENV="NAME=VALUE ...": more environment for Prism (ZANDEX_QPA_DEBUG=1).
[ -z "${PRISM_ENV:-}" ] || sed -i "2i export $PRISM_ENV" "$s/autorun.sh"
truncate -s $size "$w/disk.img"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d "$s" "$w/disk.img"
mv "$w/disk.img" "$OUT/prism-check.img"
rc=0
[ "$FROM" = store ] && export PRISM_FROM_STORE=1
timeout "${CHECK_TIMEOUT:-2400}" python3 "$ROOT/tools/prism-port/check.py" --iso "$ISO" --disk "$OUT/prism-check.img" --out "$OUT" || rc=$?
[ -z "${PRISM_LAUNCH:-}" ] || exit $rc
# The instance it made, off the disk.
inst=$(debugfs -R "ls -p /root/.local/share/PrismLauncher/instances" "$OUT/prism-check.img" 2>/dev/null |
  awk -F/ '$6 != "" && $6 != "." && $6 != ".." && $6 !~ /^[._]/ { print $6 }' | head -1)
if [ -n "$inst" ] && debugfs -R "cat /root/.local/share/PrismLauncher/instances/$inst/mmc-pack.json" "$OUT/prism-check.img" 2>/dev/null | grep -q net.minecraft; then
  echo "[prism-check] PASS: an instance is on the disk ($inst)"
else
  echo "[prism-check] FAIL: an instance is on the disk (${inst:-none})"; rc=1
fi
exit $rc
