#!/bin/bash
# Makes the Store item jdk21 or jdk25 from tools/build-jdk.sh's image (on
# hippo; JDK=21|25 as there): the JDK in lib/jvm/java-N (relative to /usr or ~/.local) and a script per tool
# in bin that runs it from there, so java, javac, jar, jshell ... are on the
# PATH. Left out: jmods (only jlink needs them), src.zip, demos, man pages, and
# jconsole/jpackage (the JDK is headless). Depends on libcxx (libjvm is C++).
# The item lands in build/jdkN/item for tools/store/publish-items.sh.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
N="${JDK:-21}"
case "$N" in 21) IMG="$HOME/jdk-port/build/images/jdk" ;; 25) IMG="$HOME/jdk25-port/build/images/jdk" ;; *) echo "JDK=21 or 25" >&2; exit 2 ;; esac
IMG="${JDK_IMAGE:-$IMG}"
item="$ROOT/build/jdk$N/item"
export PATH="/usr/lib/llvm-20/bin:$PATH"
[ -x "$IMG/bin/java" ] || { echo "no JDK in $IMG (tools/build-jdk.sh)" >&2; exit 1; }
version="$(sed -n 's/^JAVA_RUNTIME_VERSION="\(.*\)"$/\1/p' "$IMG/release")"
version="${version%%-*}"

rm -rf "$item"; mkdir -p "$item/files/bin" "$item/files/lib/jvm"
home="$item/files/lib/jvm/java-$N"
cp -a "$IMG" "$home"
rm -rf "$home/jmods" "$home/lib/src.zip" "$home/demo" "$home/man" "$home/bin/jconsole" "$home/bin/jpackage"
# Java 21 has the plain names (java, javac ...); Java 25 the same with a
# suffix (java25, javac25 ...), so both items can be installed together.
suffix=; [ "$N" = 21 ] || suffix="$N"
for tool in "$home"/bin/*; do
  name="${tool##*/}"
  # Beside the JDK wherever the item is installed (/usr/bin or ~/.local/bin).
  # libjvm needs libc++ (the libcxx item), which an account's install puts in
  # ~/.local/lib, where the loader does not look by itself.
  printf '#!/bin/sh\nd=${0%%/*}\nexport LD_LIBRARY_PATH="$d/../lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"\nexec "$d/../lib/jvm/java-%s/bin/%s" "$@"\n' "$N" "$name" > "$item/files/bin/$name$suffix"
done
cat > "$item/meta" <<META
kind=package
name=OpenJDK $N
version=$version-${ITEM_REV:-2}
summary=Java $N (LTS): the JDK, with java$suffix, javac$suffix, jar$suffix and jshell$suffix
description=OpenJDK $version, the long-term-support Java, for the terminal: the HotSpot VM with its JIT compilers and the G1, Parallel and Serial collectors, virtual threads, javac, jar, jshell, keytool and the other JDK tools, HTTPS with the JDK's own CA certificates. Headless: no AWT or Swing windows yet, and no ZGC.${suffix:+ Its commands end in $suffix (java$suffix ...), so it installs beside OpenJDK 21; the JDK itself is in lib/jvm/java-$N.}
category=Languages
publisher=The OpenJDK Community
license=GPL 2.0 with the Classpath Exception
icon=code
tone=amber
depends=libcxx
META
find "$item" -type d -exec chmod 755 {} +
chmod 755 "$item"/files/bin/*
du -sh "$item"
