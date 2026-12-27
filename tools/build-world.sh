#!/usr/bin/env bash
# Builds Zandex with its ported userland: mlibc, bash, the GNU tools, TLS and
# curl, e2fsprogs, Lua, Mesa and TinyCC, then the ISO that bundles them.
# Each port is a script in the repo's tools/; this only runs them in
# dependency order and keeps going when one fails, so one broken port does not
# cost the rest. Run it on Ubuntu 24.04 (the Zandex WSL distro, or CI:
# .github/workflows/alpha.yml installs what it needs with tools/ci/deps.sh):
#
#   bash tools/build-world.sh                          # everything
#   ONLY="bash coreutils" bash tools/build-world.sh    # just some steps
#
# Steps that already produced their output are skipped (FORCE=1 redoes them).
# A summary is printed at the end and kept in ~/zandex-world/summary.txt,
# with a log per step next to it.
set -uo pipefail

export PATH=/usr/lib/llvm-20/bin:$PATH
REPO="${ZANDEX:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
LOGS="${ZANDEX_LOGS:-$HOME/zandex-world}"
mkdir -p "$LOGS"
cd "$REPO" || exit 1
B="$REPO/build"
JOBS="$(nproc)"
export MAKEFLAGS="-j$JOBS"

declare -a RESULTS=()

# Port scripts are run through bash: some lost their executable bit in git.
run() { if [[ "$1" == *.sh ]]; then bash "$@"; else "$@"; fi; }

# step NAME OUTPUT-THAT-MEANS-DONE COMMAND...
step() {
  local name="$1" done_file="$2"; shift 2
  if [ -n "${ONLY:-}" ] && [[ " $ONLY " != *" $name "* ]]; then return 0; fi
  if [ "${FORCE:-0}" != 1 ] && [ -n "$done_file" ] && [ -e "$done_file" ]; then
    RESULTS+=("skip  $name (already built)"); echo "[world] $name: already built"; return 0
  fi
  local log="$LOGS/$name.log" t0=$SECONDS
  echo "[world] $name: building (log: $log)"
  if run "$@" >"$log" 2>&1 && { [ -z "$done_file" ] || [ -e "$done_file" ]; }; then
    RESULTS+=("ok    $name ($((SECONDS - t0)) s)")
  else
    RESULTS+=("FAIL  $name ($((SECONDS - t0)) s) - see $log")
    echo "[world] $name: FAILED, last lines:"; tail -5 "$log" | sed 's/^/    /'
  fi
}

mkdir -p "$B"
step fetch-mlibc  outside/iUserApps/outside/mlibc/meson.build  tools/fetch-mlibc.sh
step cacert       ""                                    tools/fetch-cacert.sh
step fonts        ""                                    tools/fetch-fonts.sh
step firmware     ""                                    tools/linux-port/fetch-firmware.sh
step mlibc        "$B/mlibc-root/lib/libc.so"           tools/build-mlibc.sh
step ncurses      "$B/mlibc-root/lib/libncursesw.a"     tools/build-ncurses.sh
# mlibc exports getrandom() (since iUserApps 5c825d5) but no header declares it,
# so bash would find it and then fail to compile; it uses /dev/urandom instead.
step bash         "$B/bash"                             env ac_cv_func_getrandom=no bash tools/build-bash.sh
# The same for sched_getaffinity (no CPU_SETSIZE), prctl (no sys/prctl.h) and
# the functions mlibc-sysdeps exports without any header (inotify, sendfile,
# statfs, getifaddrs, pkey_*).
NOHDR="ac_cv_func_inotify_init=no ac_cv_func_inotify_init1=no ac_cv_func_sendfile=no ac_cv_func_statfs=no ac_cv_func_fstatfs=no ac_cv_func_getifaddrs=no ac_cv_func_pkey_alloc=no ac_cv_func_pkey_mprotect=no"
# Its tree is in WSL's own disk: configure is several times faster there.
step coreutils    "$B/coreutils/ls"                     env WORK_DIR="$HOME/coreutils-port" ac_cv_func_sched_getaffinity=no gl_cv_func_sched_getaffinity3=no ac_cv_func_prctl=no ac_cv_header_sys_prctl_h=no $NOHDR bash tools/build-coreutils.sh
step make         "$B/make"                             tools/build-make.sh
for t in sed grep gzip tar awk diff cmp m4 find xargs; do
  step "$t"       "$B/$t"                               tools/build-gnu-tool.sh "$t"
done
step zlib         "$B/mlibc-root/lib/libz.a"            tools/build-zlib.sh
step zstd         "$B/mlibc-root/lib/libzstd.a"         tools/build-zstd.sh
step openssl      "$B/openssl/libcrypto.so.3"           tools/build-openssl.sh
step libcurl      "$B/mlibc-root/lib/libcurl.a"         tools/build-libcurl.sh
step curl         "$B/curl/curl"                        tools/build-curl.sh
step libpng       "$B/mlibc-root/lib/libpng16.a"        tools/build-libpng.sh
step libjpeg      "$B/mlibc-root/lib/libjpeg.a"         tools/build-libjpeg.sh
step e2fsprogs    "$B/e2fsprogs/mke2fs"                 tools/build-e2fsprogs.sh
step lua          "$B/lua/item/files/bin/lua"                          tools/build-lua.sh
# The GPU: Mesa (OpenGL, Vulkan) and what it needs. libc++ in the sysroot also
# makes the compositor the mlibc one, and Mesa's headers give that one its GPU
# drawing: without these the image quietly gets the native compositor, which
# draws on the CPU only.
step libcxx       "$B/mlibc-root/lib/libc++.a"          tools/build-libcxx.sh
step libdrm       "$B/drm-probe/drm-probe"              tools/build-libdrm.sh
step mesa         "$B/mesa-root/initrd/vk-window"       tools/build-mesa.sh
step vulkan-loader "$B/vulkan-loader/vk-probe"          tools/build-vulkan-loader.sh

# The ISO, with TinyCC, picking up everything above (cmake looks for each
# port's output when it configures, so it has to run again).
iso() {
  cmake -S . -B build -G Ninja -DINSTANTOS_ENABLE_TCC=ON &&
  # TinyCC's sysroot is made from libinstant's crt0, libinstant and the loader.
  cmake --build build --target instant_c_crt0 ilibcxx ld-instantos --parallel "$JOBS" &&
  bash tools/build-tcc-sysroot.sh &&
  TCC_NATIVE_BUILD=1 TCC_SKIP_SYSROOT=1 bash tools/build-tcc.sh &&
  cmake --build build --target iso --parallel "$JOBS"
}
FORCE=1 step iso "$B/iboot.iso" iso

{
  echo "Zandex world build, $(date '+%Y-%m-%d %H:%M')"
  printf '%s\n' "${RESULTS[@]}"
} | tee "$LOGS/summary.txt"
grep -q '^FAIL' "$LOGS/summary.txt" && exit 1 || exit 0
