#!/usr/bin/env bash
# GLFW's Zandex platform through LWJGL (plans/java.md step 3), on hippo with
# KVM: the desktop image (ISO=, default build/iboot.iso; it needs bash and
# Mesa) with a disk holding OpenJDK, LWJGL V's jars and natives (with
# libglfw.so from tools/build-lwjgl-deps.sh glfw) and
# tools/lwjgl-port/java/GlfwCheck.java, which /autorun.sh starts once the
# desktop is up; tools/lwjgl-port/glfw_check.py works it over QMP (keys, text,
# buttons, the wheel, the pointer lock). Passes only with
# "[glfw-check] SCORE ... fail=0".
#   LWJGL=3.3.3 (Java 21, Minecraft 1.21.x; the default) or 3.4.1 (Java 25, 26.1-26.2)
#   LWJGL=3.4.3 (Java 25, 26.3+): SDL3 instead (libSDL3.so from tools/build-sdl3.sh,
#   tools/lwjgl-port/java/SdlCheck.java, same lines, same driver)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${WORK:-$HOME/lwjgl-port}"
V="${LWJGL:-3.3.3}"
OUT="${OUT_DIR:-$WORK/glfw-check-$V}"
ISO="${ISO:-$ROOT/build/iboot.iso}"
MLIBC_ROOT="${MLIBC_ROOT:-$ROOT/build/mlibc-root}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
if [ "${V%.*}" = 3.3 ]; then JDK="${JDK:-$HOME/jdk-port/build/images/jdk}" JV=21
else JDK="${JDK:-$HOME/jdk25-port/build/images/jdk}" JV=25; fi
[ -f "$ISO" ] || { echo "missing $ISO" >&2; exit 2; }
[ -x "$JDK/bin/java" ] || { echo "no JDK at $JDK (tools/build-jdk.sh)" >&2; exit 2; }
if [ "$V" = 3.4.3 ]; then WIN=sdl PROG=SdlCheck LIB=libSDL3.so HOW=tools/build-sdl3.sh
else WIN=glfw PROG=GlfwCheck LIB=libglfw.so HOW="tools/build-lwjgl-deps.sh glfw"; fi
[ -f "$WORK/out/deps/$LIB" ] || { echo "no $LIB ($HOW)" >&2; exit 2; }
[ -f "$WORK/out/$V/liblwjgl.so" ] || { echo "no natives for $V (LWJGL=$V tools/build-lwjgl.sh)" >&2; exit 2; }
mkdir -p "$OUT"

jars="$WORK/jars/$V"; mkdir -p "$jars"
for m in lwjgl lwjgl-$WIN lwjgl-opengl; do
  [ -s "$jars/$m.jar" ] || curl -sSfL -o "$jars/$m.jar" "https://repo1.maven.org/maven2/org/lwjgl/$m/$V/$m-$V.jar"
done

w=$(mktemp -d "$HOME/glfw-check.XXXXXX"); trap 'rm -rf "$w"' EXIT
s="$w/stage"
mkdir -p "$s/usr/lib/jvm" "$s/opt/lwjgl/jars" "$s/opt/lwjgl/natives" "$s/java" "$s/tmp" "$s/root"
for f in libc++.so.1 libc++abi.so.1 libunwind.so.1; do llvm-strip -o "$s/usr/lib/$f" "$MLIBC_ROOT/lib/$f"; done
cp -a "$JDK" "$s/usr/lib/jvm/java-$JV"
for m in lwjgl lwjgl-$WIN lwjgl-opengl; do cp "$jars/$m.jar" "$s/opt/lwjgl/jars/"; done
cp "$WORK/out/$V"/*.so* "$WORK/out/deps"/*.so "$s/opt/lwjgl/natives/"
cp "$ROOT/tools/lwjgl-port/java/$PROG.java" "$s/java/"
cat > "$s/autorun.sh" <<EOF
exec > /autorun.log 2>&1
export LD_LIBRARY_PATH=/usr/lib HOME=/root
echo "GLFWCHECK step java-version" > /dev/console
/usr/lib/jvm/java-$JV/bin/java -version > /dev/console 2>&1
echo 'public class Hi { public static void main(String[] a) { System.out.println("GLFWCHECK step hello"); } }' > /tmp/Hi.java
/usr/lib/jvm/java-$JV/bin/java /tmp/Hi.java > /dev/console 2>&1
echo "GLFWCHECK step check" > /dev/console
/usr/lib/jvm/java-$JV/bin/java -cp '/opt/lwjgl/jars/*' -Dorg.lwjgl.librarypath=/opt/lwjgl/natives /java/$PROG.java
echo "GLFWCHECK exit \$?" > /dev/console
EOF
truncate -s 2048M "$w/disk.img"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d "$s" "$w/disk.img"
mv "$w/disk.img" "$OUT/glfw-check.img"
timeout "${CHECK_TIMEOUT:-900}" python3 "$ROOT/tools/lwjgl-port/glfw_check.py" --iso "$ISO" --disk "$OUT/glfw-check.img" --out "$OUT"
