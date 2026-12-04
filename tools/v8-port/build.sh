#!/bin/bash
# Cross-builds V8 for InstantOS in $PORT/v8 (tools/v8-port/fetch.sh got it).
#
#   build.sh [TARGET...]      default: d8
#
# V8 is told it targets Linux on x64; its compiler for the target is the
# Ladybird port's instantos-cc (mlibc's headers and libraries, LLVM 20's libc++
# from build/mlibc-root) driving V8's own clang, so every flag GN passes is
# known to it. The programs the build runs (torque, mksnapshot, ...) are built
# for the host by V8's stock toolchain and sysroot.
set -e
here="$(cd "$(dirname "$0")" && pwd)"
TREE="$(cd "$here/../.." && pwd)"
PORT="${PORT:-$HOME/v8-port}"
V8="$PORT/v8"
OUT="${OUT:-out/instantos}"
CLANG="$V8/third_party/llvm-build/Release+Asserts/bin"
export PATH="$PORT/depot_tools:$PATH"
[ -f "$TREE/build/mlibc-root/lib/libc++.so" ] || { echo "build/mlibc-root lacks libc++: tools/build-mlibc.sh, LIBCXX_FULL=1 tools/build-libcxx.sh" >&2; exit 1; }
[ -e "$TREE/tools/ladybird-port/instantos-c++" ] || ln -s instantos-cc "$TREE/tools/ladybird-port/instantos-c++"

# The target's compiler: GN's --target and --sysroot (the host's) are dropped,
# instantos-cc gives its own.
mkdir -p "$PORT/bin"
for name in cc c++; do
  cat > "$PORT/bin/v8-$name" <<END
#!/bin/bash
args=()
for a in "\$@"; do
  case "\$a" in --target=*|--sysroot=*) ;; *) args+=("\$a") ;; esac
done
LLVM_BIN="$CLANG" MLIBC_ROOT="$TREE/build/mlibc-root" exec "$TREE/tools/ladybird-port/instantos-$name" "\${args[@]}"
END
  chmod +x "$PORT/bin/v8-$name"
done

mkdir -p "$V8/build/toolchain/instantos"
cat > "$V8/build/toolchain/instantos/BUILD.gn" <<END
import("//build/toolchain/gcc_toolchain.gni")

gcc_toolchain("x64") {
  cc = "$PORT/bin/v8-cc"
  cxx = "$PORT/bin/v8-c++"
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

python3 "$here/patch-v8.py" "$V8"

cd "$V8"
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
symbol_level = 1
use_custom_libcxx = false
use_custom_libcxx_for_host = true
treat_warnings_as_errors = false
clang_use_chrome_plugins = false
is_cfi = false
use_thin_lto = false
use_glib = false
v8_enable_sandbox = false
v8_enable_i18n_support = ${V8_I18N:-true}
v8_use_external_startup_data = false
${V8_EXTRA_ARGS:-}
END
if ! cmp -s "$OUT/args.gn.new" "$OUT/args.gn"; then
  mv "$OUT/args.gn.new" "$OUT/args.gn"
  buildtools/linux64/gn gen "$OUT"
fi
[ $# -gt 0 ] || set -- d8
NINJA="$V8/third_party/ninja/ninja"; [ -x "$NINJA" ] || NINJA=ninja
"$NINJA" -C "$OUT" -j "${JOBS:-6}" -k "${KEEP:-1}" "$@"
