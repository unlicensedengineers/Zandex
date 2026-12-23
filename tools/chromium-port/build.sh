#!/bin/bash
# Cross-builds Chromium for InstantOS in $PORT/src (tools/chromium-port/fetch.sh
# got it), the way tools/v8-port/build.sh builds V8.
#
#   build.sh [TARGET...]      default: content_shell
#   KEEP=0   keep going past errors;  JOBS=N;  GEN_ONLY=1  stop after gn gen
#
# Chromium is told it targets Linux on x64 with the headless Ozone platform.
# Its compiler for the target is the Ladybird port's instantos-cc (mlibc's
# headers and libraries) driving Chromium's own clang; the programs the build
# runs are built for the host by Chromium's stock toolchain and sysroot.
set -e
here="$(cd "$(dirname "$0")" && pwd)"
TREE="$(cd "$here/../.." && pwd)"
PORT="${PORT:-$HOME/chromium-port}"
# Chromium builds in its own tree, src-chrome (a hard-linked copy of src
# without Electron's patches), when there is one; Electron (CR_SRC=src, set by
# tools/electron-port/build.sh) in src. Files in them are replaced, never
# written in place, so the copies stay apart.
SRC="${CR_SRC:-$(if [ -d "$PORT/src-chrome" ]; then echo "$PORT/src-chrome"; else echo "$PORT/src"; fi)}"
OUT="${OUT:-out/instantos}"
CLANG="$SRC/third_party/llvm-build/Release+Asserts/bin"
# depot_tools last: its gn wrapper fails without gclient's bootstrap, and
# Electron's Node runs `gn` (tools/electron-port/build.sh puts the tree's first).
export PATH="$PATH:$PORT/depot_tools" DEPOT_TOOLS_UPDATE=0
[ -e "$TREE/tools/ladybird-port/instantos-c++" ] || ln -s instantos-cc "$TREE/tools/ladybird-port/instantos-c++"

# Linux's kernel headers (linux/, asm/, asm-generic/) from Chromium's host
# sysroot, searched after mlibc's and the ports' own: Chromium includes dozens.
SYSROOT="$SRC/build/linux/debian_bullseye_amd64-sysroot"
mkdir -p "$PORT/kernel-headers"
ln -sfn "$SYSROOT/usr/include/linux" "$PORT/kernel-headers/linux"
ln -sfn "$SYSROOT/usr/include/asm-generic" "$PORT/kernel-headers/asm-generic"
ln -sfn "$SYSROOT/usr/include/x86_64-linux-gnu/asm" "$PORT/kernel-headers/asm"

# Every Linux syscall number under both names (SYS_x, __NR_x), for the ports'
# <sys/syscall.h>; syscall() itself answers ENOSYS for all but a few.
# Both headers reach every compile, so they are replaced only when their text
# changes (a new mtime alone makes ninja rebuild nearly everything).
mkdir -p "$PORT/cr-include"
put() { if cmp -s "$1" "$2"; then rm -f "$1"; else mv "$1" "$2"; fi; }
{
  echo '#include <asm/unistd_64.h>'
  sed -n 's/^#define __NR_\([a-z0-9_]*\) .*/#define SYS_\1 __NR_\1/p' "$SYSROOT/usr/include/x86_64-linux-gnu/asm/unistd_64.h"
} > "$PORT/cr-include/.syscalls.new"
put "$PORT/cr-include/.syscalls.new" "$PORT/cr-include/instantos-linux-syscalls.h"
tr -d '\r' < "$here/cr-compat.h" > "$PORT/cr-include/.compat.new"
put "$PORT/cr-include/.compat.new" "$PORT/cr-include/cr-compat.h"

# glibc names Rust's std (built for linux-gnu) links against; added to every link.
mkdir -p "$PORT/lib"
LLVM_BIN="$CLANG" MLIBC_ROOT="$TREE/build/mlibc-root" "$TREE/tools/ladybird-port/instantos-cc"   -O2 -fPIC -c "$here/glibc-compat.c" -o "$PORT/lib/glibc-compat.o"
rm -f "$PORT/lib/libcr-glibc.a"
"$CLANG/llvm-ar" rcs "$PORT/lib/libcr-glibc.a" "$PORT/lib/glibc-compat.o"

# The target's compiler: GN's --target and --sysroot (the host's) are dropped,
# instantos-cc gives its own.
mkdir -p "$PORT/bin"
for name in cc c++; do
  cat > "$PORT/bin/cr-$name" <<END
#!/bin/bash
args=(); link=1
for a in "\$@"; do
  case "\$a" in --target=*|--sysroot=*) ;; -c|-E|-S) link=0; args+=("\$a") ;; *) args+=("\$a") ;; esac
done
# Chromium links its own libc++ with -nostdlib++ and counts on libgcc's
# unwinder: ours is LLVM's libunwind, static in each program and library.
[ \$link = 1 ] && args+=(-l:libunwind.a "$PORT/lib/libcr-glibc.a")
# Chromium brings its own libc++ (use_custom_libcxx): the sysroot's headers
# stay out (INSTANTOS_BUILDING_LIBCXX), and libc++ takes its built-in
# character table, as mlibc has none of glibc's.
INSTANTOS_BUILDING_LIBCXX=1 INSTANTOS_C_HEADERS_LAST=1 INSTANTOS_KERNEL_HEADERS="$PORT/kernel-headers" LLVM_BIN="$CLANG" MLIBC_ROOT="$TREE/build/mlibc-root" exec "$TREE/tools/ladybird-port/instantos-$name" -D_LIBCPP_PROVIDES_DEFAULT_RUNE_TABLE -DINSTANTOS_FULL_LINUX_SYSCALLS -idirafter "$PORT/cr-include" -include "$PORT/cr-include/cr-compat.h" "\${args[@]}"
END
  chmod +x "$PORT/bin/cr-$name"
done

mkdir -p "$SRC/build/toolchain/instantos"
rm -f "$SRC/build/toolchain/instantos/BUILD.gn"
cat > "$SRC/build/toolchain/instantos/BUILD.gn" <<END
import("//build/toolchain/gcc_toolchain.gni")

gcc_toolchain("x64") {
  cc = "$PORT/bin/cr-cc"
  cxx = "$PORT/bin/cr-c++"
  ld = cxx
  ar = "$CLANG/llvm-ar"
  nm = "$CLANG/llvm-nm"
  readelf = "$CLANG/llvm-readelf"
  toolchain_args = {
    current_cpu = "x64"
    current_os = "linux"
    is_clang = true
  }
}
END

python3 "$here/patch-chromium.py" "$SRC"

# The InstantOS Ozone platform (tools/chromium-port/ozone), beside headless:
# only files whose text changed are copied, so nothing rebuilds for nothing.
mkdir -p "$SRC/ui/ozone/platform/instantos"
for f in "$here"/ozone/*; do
  tr -d '\r' < "$f" > "$SRC/ui/ozone/platform/instantos/.new"
  put "$SRC/ui/ozone/platform/instantos/.new" "$SRC/ui/ozone/platform/instantos/$(basename "$f")"
done
# File dialogs through /bin/file-chooser (tools/chromium-port/shell_dialogs).
for f in "$here"/shell_dialogs/*; do
  tr -d '\r' < "$f" > "$SRC/ui/shell_dialogs/.new"
  put "$SRC/ui/shell_dialogs/.new" "$SRC/ui/shell_dialogs/$(basename "$f")"
done
# Sound through audio-manager (tools/chromium-port/audio).
mkdir -p "$SRC/media/audio/instantos"
for f in "$here"/audio/*; do
  tr -d '\r' < "$f" > "$SRC/media/audio/instantos/.new"
  put "$SRC/media/audio/instantos/.new" "$SRC/media/audio/instantos/$(basename "$f")"
done

# Screen sharing through the compositor's capture sessions (tools/chromium-port/webrtc).
mkdir -p "$SRC/third_party/webrtc/modules/desktop_capture/instantos"
for f in "$here"/webrtc/*; do
  tr -d '\r' < "$f" > "$SRC/third_party/webrtc/modules/desktop_capture/instantos/.new"
  put "$SRC/third_party/webrtc/modules/desktop_capture/instantos/.new" \
      "$SRC/third_party/webrtc/modules/desktop_capture/instantos/$(basename "$f")"
done

# Chrome's own InstantOS pieces (D-Bus's stand-ins).
tr -d '\r' < "$here/chrome/instantos_stubs.cc" > "$SRC/chrome/browser/.new"
put "$SRC/chrome/browser/.new" "$SRC/chrome/browser/instantos_stubs.cc"

cd "$SRC"
mkdir -p "$OUT"
cat > "$OUT/args.gn.new" <<END
target_os = "linux"
target_cpu = "x64"
custom_toolchain = "//build/toolchain/instantos:x64"
host_toolchain = "//build/toolchain/linux:clang_x64"
v8_snapshot_toolchain = "//build/toolchain/linux:clang_x64"
is_debug = false
dcheck_always_on = false
is_component_build = false
is_official_build = false
symbol_level = 0
blink_symbol_level = 0
v8_symbol_level = 0
treat_warnings_as_errors = false
clang_use_chrome_plugins = false
is_cfi = false
use_thin_lto = false
chrome_pgo_phase = 0
use_siso = false
use_clang_modules = false
use_remoteexec = false

# One screen-less platform first; ours comes later.
use_ozone = true
ozone_auto_platforms = false
ozone_platform = "headless"
ozone_platform_headless = true
ozone_extra_path = "//ui/ozone/platform/instantos/ozone_extra.gni"
use_xkbcommon = false
use_gtk = false
use_qt5 = false
use_qt6 = false
use_glib = false
use_gio = false
use_dbus = false
use_udev = false
use_cups = false
use_alsa = false
use_pulseaudio = false
use_pangocairo = false
use_libpci = false
use_kerberos = false
use_vaapi = false
use_v4l2_codec = false
use_nss_client_certs = false
use_nss_server_certs = false
use_system_libdrm = false
use_system_minigbm = false
use_bundled_fontconfig = true
use_seccomp_bpf = false
rtc_use_pipewire = false
enable_openxr = false
crashpad_http_transport_impl = "socket"
use_aura = true
proprietary_codecs = true
ffmpeg_branding = "Chrome"
v8_enable_sandbox = false
# Widevine through the component updater (never bundled: Google licenses it);
# cdm-shim loads it (plans/widevine.md).
enable_widevine = true
v8_use_external_startup_data = true
${CR_EXTRA_ARGS:-}
END
if ! cmp -s "$OUT/args.gn.new" "$OUT/args.gn" || [ ! -f "$OUT/build.ninja" ]; then
  mv "$OUT/args.gn.new" "$OUT/args.gn"
  buildtools/linux64/gn gen "$OUT"
fi
[ -n "${GEN_ONLY:-}" ] && exit 0
[ $# -gt 0 ] || set -- content_shell
exec "$SRC/third_party/ninja/ninja" -C "$OUT" -j "${JOBS:-6}" -k "${KEEP:-1}" "$@"
