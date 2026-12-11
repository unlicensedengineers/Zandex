#!/usr/bin/env bash
# LWJGL's natives in Zandex (plans/java.md step 2), on hippo with KVM: the
# natives of tools/build-lwjgl.sh (3.3.3, 3.4.1, 3.4.3) and
# tools/build-lwjgl-deps.sh with LWJGL's jars from Maven Central, each version
# in /opt/lwjgl/V/{jars,natives}, Mesa's EGL libraries in /usr/lib (for the
# libGL shim), OpenJDK 21 and 25 (tools/build-jdk.sh, JDK=25). Runs
# tools/lwjgl-port/java/LwjglCheck.java per version (3.3.3 on Java 21, as
# Minecraft 1.21.x; 3.4.x on Java 25, as Minecraft 26.x), then Java 25's own
# Core.java and Net.java. Passes only with "[threads] SCORE ... fail=0".
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${WORK:-$HOME/lwjgl-port}"
JDK25="${JDK25:-$HOME/jdk25-port/build/images/jdk}"
MESA="$ROOT/build/mesa-root/lib/mlibc"
VERSIONS="${VERSIONS:-3.3.3 3.4.1 3.4.3}"
MODULES="lwjgl lwjgl-stb lwjgl-jemalloc lwjgl-freetype lwjgl-opengl lwjgl-tinyfd lwjgl-vma lwjgl-vulkan lwjgl-shaderc lwjgl-spvc"
export PATH="/usr/lib/llvm-20/bin:$PATH"
[ -x "$JDK25/bin/java" ] || { echo "no JDK 25 at $JDK25 (JDK=25 tools/build-jdk.sh)" >&2; exit 2; }
[ -f "$WORK/out/deps/libfreetype.so" ] || { echo "no deps (tools/build-lwjgl-deps.sh)" >&2; exit 2; }

extra="$WORK/check-root"
rm -rf "$extra"; mkdir -p "$extra/usr/lib/jvm" "$extra/java/lwjgl"
cp -a "$JDK25" "$extra/usr/lib/jvm/java-25"
for lib in libEGL.so.1 libGLESv2.so.2 libglapi.so.0 libgallium-24.3.4.so; do llvm-strip -o "$extra/usr/lib/$lib" "$MESA/$lib"; done
cp "$ROOT/tools/lwjgl-port/java/LwjglCheck.java" "$ROOT/assets/fonts/Inter-Regular.ttf" "$extra/java/lwjgl/"
cmds=()
for v in $VERSIONS; do
  [ -f "$WORK/out/$v/liblwjgl.so" ] || { echo "no natives for $v (LWJGL=$v tools/build-lwjgl.sh)" >&2; exit 2; }
  jars="$WORK/jars/$v"; mkdir -p "$jars"
  for m in $MODULES; do
    [ -s "$jars/$m.jar" ] || curl -sSfL -o "$jars/$m.jar" "https://repo1.maven.org/maven2/org/lwjgl/$m/$v/$m-$v.jar"
  done
  d="$extra/opt/lwjgl/$v"; mkdir -p "$d/jars" "$d/natives"
  cp "$jars"/*.jar "$d/jars/"
  cp "$WORK/out/$v"/*.so* "$WORK/out/deps"/*.so "$d/natives/"
  java=/usr/lib/jvm/java-25/bin/java; [ "${v%.*}" = 3.3 ] && java=/usr/lib/jvm/java-21/bin/java
  cmds+=("$java -cp /opt/lwjgl/$v/jars/* -Dorg.lwjgl.librarypath=/opt/lwjgl/$v/natives /java/lwjgl/LwjglCheck.java /java/lwjgl/Inter-Regular.ttf")
done
J25=/usr/lib/jvm/java-25/bin/java
export EXTRA_ROOT="$extra" DISK_MB="${DISK_MB:-2048}" OUT_DIR="${OUT_DIR:-$WORK/suite}"
exec bash "$ROOT/tools/jdk-port/run-suite.sh" "${cmds[@]}" "$J25 -version" "$J25 /java/Core.java" "$J25 /java/Net.java ${NET:-}"
