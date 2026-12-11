#!/usr/bin/env bash
# OpenAL Soft's Zandex backend through LWJGL (plans/java.md step 4), on hippo
# with KVM: the desktop image (ISO=, default build/iboot.iso) with an HDA codec
# QEMU records, and a disk holding OpenJDK, LWJGL V's jars and natives (with
# libopenal.so from tools/build-lwjgl-deps.sh openal) and
# tools/lwjgl-port/java/AlCheck.java, which /autorun.sh starts once the desktop
# is up; tools/lwjgl-port/openal_check.py checks the device and the recording
# (pitch, length, left/right). Passes only with "[openal-check] SCORE ... fail=0".
#   LWJGL=3.3.3 (Java 21; the default), 3.4.1 or 3.4.3 (Java 25)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${WORK:-$HOME/lwjgl-port}"
V="${LWJGL:-3.3.3}"
OUT="${OUT_DIR:-$WORK/openal-check-$V}"
ISO="${ISO:-$ROOT/build/iboot.iso}"
MLIBC_ROOT="${MLIBC_ROOT:-$ROOT/build/mlibc-root}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
if [ "${V%.*}" = 3.3 ]; then JDK="${JDK:-$HOME/jdk-port/build/images/jdk}" JV=21
else JDK="${JDK:-$HOME/jdk25-port/build/images/jdk}" JV=25; fi
[ -f "$ISO" ] || { echo "missing $ISO" >&2; exit 2; }
[ -x "$JDK/bin/java" ] || { echo "no JDK at $JDK (tools/build-jdk.sh)" >&2; exit 2; }
[ -f "$WORK/out/deps/libopenal.so" ] || { echo "no libopenal.so (tools/build-lwjgl-deps.sh openal)" >&2; exit 2; }
[ -f "$WORK/out/$V/liblwjgl.so" ] || { echo "no natives for $V (LWJGL=$V tools/build-lwjgl.sh)" >&2; exit 2; }
mkdir -p "$OUT"

jars="$WORK/jars/$V"; mkdir -p "$jars"
for m in lwjgl lwjgl-openal; do
  [ -s "$jars/$m.jar" ] || curl -sSfL -o "$jars/$m.jar" "https://repo1.maven.org/maven2/org/lwjgl/$m/$V/$m-$V.jar"
done

w=$(mktemp -d "$HOME/openal-check.XXXXXX"); trap 'rm -rf "$w"' EXIT
s="$w/stage"
mkdir -p "$s/usr/lib/jvm" "$s/opt/lwjgl/jars" "$s/opt/lwjgl/natives" "$s/java" "$s/tmp" "$s/root"
for f in libc++.so.1 libc++abi.so.1 libunwind.so.1; do llvm-strip -o "$s/usr/lib/$f" "$MLIBC_ROOT/lib/$f"; done
cp -a "$JDK" "$s/usr/lib/jvm/java-$JV"
for m in lwjgl lwjgl-openal; do cp "$jars/$m.jar" "$s/opt/lwjgl/jars/"; done
cp "$WORK/out/$V"/*.so* "$WORK/out/deps"/*.so "$s/opt/lwjgl/natives/"
cp "$ROOT/tools/lwjgl-port/java/AlCheck.java" "$s/java/"
cat > "$s/autorun.sh" <<EOF
exec > /autorun.log 2>&1
export LD_LIBRARY_PATH=/usr/lib HOME=/root
echo "ALCHECK step check" > /dev/console
/usr/lib/jvm/java-$JV/bin/java -cp '/opt/lwjgl/jars/*' -Dorg.lwjgl.librarypath=/opt/lwjgl/natives /java/AlCheck.java
echo "ALCHECK exit \$?" > /dev/console
EOF
truncate -s 2048M "$w/disk.img"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d "$s" "$w/disk.img"
mv "$w/disk.img" "$OUT/openal-check.img"
timeout "${CHECK_TIMEOUT:-900}" python3 "$ROOT/tools/lwjgl-port/openal_check.py" --iso "$ISO" --disk "$OUT/openal-check.img" --out "$OUT"
