#!/usr/bin/env bash
# JNA's native part (libjnidispatch.so) for Zandex, one per JNA version the
# Minecraft versions use (plans/java.md step 5): the jars carry only glibc
# builds, and JNA insists on its own native version (5.15.0 wants 7.0.2,
# 5.19.1 wants 7.0.4). Built from JNA's tag with instantos-cc against the
# sysroot's static libffi (tools/build-python.sh puts it there) and a JDK's
# JNI headers; the native version is read from the release jar itself.
# Out: $OUT_DIR/V/libjnidispatch.so (default ~/lwjgl-port/out/jna). The
# minecraft script passes -Djna.boot.library.path=lib/jna/V.
#   JNA_VERSIONS="5.15.0 5.19.1" tools/build-jna.sh
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MLIBC_ROOT="${MLIBC_ROOT:-$ROOT/build/mlibc-root}"
WORK="${WORK_DIR:-$HOME/jna-port}"
OUT="${OUT_DIR:-$HOME/lwjgl-port/out/jna}"
JDK="${JDK:-$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")}"
CC="$ROOT/tools/ladybird-port/instantos-cc"
export PATH="/usr/lib/llvm-20/bin:$PATH" MLIBC_ROOT
[ -f "$MLIBC_ROOT/lib/libffi.a" ] || { echo "no libffi.a in $MLIBC_ROOT (tools/build-python.sh)" >&2; exit 2; }
[ -f "$JDK/include/jni.h" ] || { echo "no JDK with jni.h at $JDK" >&2; exit 2; }
mkdir -p "$WORK" "$OUT"

for v in ${JNA_VERSIONS:-5.15.0 5.19.1}; do
  src="$WORK/jna-$v"
  [ -d "$src" ] || git -c advice.detachedHead=false clone -q --depth 1 --branch "$v" \
    https://github.com/java-native-access/jna.git "$src"
  jar="$WORK/jna-$v.jar"
  [ -s "$jar" ] || curl -sSfL -o "$jar" "https://repo1.maven.org/maven2/net/java/dev/jna/jna/$v/jna-$v.jar"
  rm -rf "$WORK/v-$v"; mkdir -p "$WORK/v-$v"
  (cd "$WORK/v-$v" && unzip -q "$jar" com/sun/jna/Version.class)
  native="$("$JDK/bin/javap" -constants -cp "$WORK/v-$v" com.sun.jna.Version |
            sed -n 's/.*VERSION_NATIVE = "\([^"]*\)".*/\1/p')"
  [ -n "$native" ] || { echo "no VERSION_NATIVE in $jar" >&2; exit 1; }
  # The JNI headers, as JNA's build makes them (javac -h over its sources).
  b="$WORK/build-$v"; rm -rf "$b"; mkdir -p "$b/classes" "$b/headers"
  "$JDK/bin/javac" -nowarn -XDignore.symbol.file -d "$b/classes" -h "$b/headers" \
    -sourcepath "$src/src" "$src/src/com/sun/jna/Native.java" "$src/src/com/sun/jna/Pointer.java" \
    "$src/src/com/sun/jna/CallbackReference.java" 2>&1 | grep -v '^Note:' || true
  [ -f "$b/headers/com_sun_jna_Native.h" ] || { echo "javac -h made no headers" >&2; exit 1; }
  mkdir -p "$OUT/$v"
  "$CC" -shared -fPIC -O2 -o "$OUT/$v/libjnidispatch.so" \
    -include "$ROOT/tools/jna-port/compat.h" -D_REENTRANT -DHAVE_PROTECTION -DNO_JAWT -DFFI_STATIC_BUILD \
    -DJNA_JNI_VERSION="\"$native\"" -DCHECKSUM='""' \
    -I"$b/headers" -I"$JDK/include" -I"$JDK/include/linux" -I"$src/native" \
    "$src/native/dispatch.c" "$src/native/callback.c" \
    -Wl,-soname,libjnidispatch.so,-Bsymbolic "$MLIBC_ROOT/lib/libffi.a"
  llvm-strip "$OUT/$v/libjnidispatch.so"
  echo "JNA $v (native $native): $OUT/$v/libjnidispatch.so"
done
