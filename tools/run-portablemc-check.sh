#!/usr/bin/env bash
# Minecraft through portablemc (plans/java.md step 5), on hippo with KVM: the
# desktop image (ISO=, default build/iboot.iso) and a disk laid out as the
# Store items would install it: /usr/bin/portablemc and minecraft
# (tools/build-portablemc.sh), OpenJDK 21 and 25 in /usr/lib/jvm/java-N, LWJGL's
# natives in /usr/lib/lwjgl/V. /autorun.sh runs `minecraft VERSION --demo`,
# which downloads the game inside the OS. tools/portablemc-port/pmc_check.py
# checks the game's log and the title screen. Passes only with
# "[pmc-check] SCORE ... fail=0".
#   MC=1.21.4 (Java 21, LWJGL 3.3.3, GLFW; the default) or 26.4 (Java 25, SDL3)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${WORK:-$HOME/lwjgl-port}"
MC="${MC:-1.21.4}"
OUT="${OUT_DIR:-$HOME/pmc-check-$MC}"
ISO="${ISO:-$ROOT/build/iboot.iso}"
MLIBC_ROOT="${MLIBC_ROOT:-$ROOT/build/mlibc-root}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
case "$MC" in 1.*) LW=3.3.3 ;; *) LW=3.4.3 ;; esac
PMC="$ROOT/build/portablemc-cli/item/files/bin"
[ -f "$ISO" ] || { echo "missing $ISO" >&2; exit 2; }
[ -x "$PMC/portablemc" ] || { echo "no portablemc (tools/build-portablemc.sh)" >&2; exit 2; }
for d in "$HOME/jdk-port/build/images/jdk" "$HOME/jdk25-port/build/images/jdk"; do
  [ -x "$d/bin/java" ] || { echo "no JDK at $d (tools/build-jdk.sh)" >&2; exit 2; }
done
for v in 3.3.3 3.4.3; do
  [ -f "$WORK/out/$v/liblwjgl.so" ] || { echo "no natives for $v (LWJGL=$v tools/build-lwjgl.sh)" >&2; exit 2; }
done
mkdir -p "$OUT"

w=$(mktemp -d "$HOME/pmc-check.XXXXXX"); trap 'rm -rf "$w"' EXIT
s="$w/stage"
mkdir -p "$s/usr/bin" "$s/usr/lib/jvm" "$s/tmp" "$s/root"
for f in libc++.so.1 libc++abi.so.1 libunwind.so.1; do llvm-strip -o "$s/usr/lib/$f" "$MLIBC_ROOT/lib/$f"; done
cp -a "$HOME/jdk-port/build/images/jdk" "$s/usr/lib/jvm/java-21"
cp -a "$HOME/jdk25-port/build/images/jdk" "$s/usr/lib/jvm/java-25"
rm -rf "$s"/usr/lib/jvm/*/jmods "$s"/usr/lib/jvm/*/lib/src.zip
for v in 3.3.3 3.4.3; do
  mkdir -p "$s/usr/lib/lwjgl/$v"
  cp "$WORK/out/$v"/*.so* "$WORK/out/deps"/*.so "$s/usr/lib/lwjgl/$v/"
done
[ -f "$WORK/out/jna/5.15.0/libjnidispatch.so" ] || { echo "no JNA natives (tools/build-jna.sh)" >&2; exit 2; }
mkdir -p "$s/usr/lib/jna"; cp -a "$WORK/out/jna/." "$s/usr/lib/jna/"
cp "$PMC/portablemc" "$PMC/minecraft" "$s/usr/bin/"
# PMC_STAGE=DIR: more files for the disk (DIR's tree copied over its root).
[ -z "${PMC_STAGE:-}" ] || cp -a "$PMC_STAGE/." "$s/"
cat > "$s/autorun.sh" <<EOF
exec > /autorun.log 2>&1
export LD_LIBRARY_PATH=/usr/lib HOME=/root PATH=/usr/bin:/bin ${PMC_ENV:-}
c() { echo "PMCHECK \$*" > /dev/console; }
c "version \$(portablemc --version | head -1)"
${PMC_PRE:+( $PMC_PRE ) > /pre.log 2>&1}
start=\$(date +%s)
minecraft $MC --demo 2>&1 | tee /mc.log |
  grep -a --line-buffered -E 'Backend library|JNA|jna|oshi|OpenAL initialized|Sound engine|atlas/blocks|Setting user|LWJGL|Exception|ERROR|FATAL|error|Stopping|crash' |
  sed -u 's/^/PMCHECK mc: /' > /dev/console
c "exit \${PIPESTATUS[0]} after \$(( \$(date +%s) - start )) s"
EOF
truncate -s 8G "$w/disk.img"
mke2fs -q -F -b 4096 -O "has_journal,extent,filetype,sparse_super,^metadata_csum,^64bit,^uninit_bg,^dir_index" \
  -E lazy_itable_init=0,lazy_journal_init=0 -d "$s" "$w/disk.img"
mv "$w/disk.img" "$OUT/pmc-check.img"
PMC_LWJGL="$LW" timeout "${CHECK_TIMEOUT:-5400}" python3 "$ROOT/tools/portablemc-port/pmc_check.py" \
  --iso "$ISO" --disk "$OUT/pmc-check.img" --out "$OUT"
