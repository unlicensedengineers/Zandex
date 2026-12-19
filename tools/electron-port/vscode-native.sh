#!/bin/bash
# Cross-builds VS Code's native Node modules for Zandex against our Electron's
# headers (out/electron/gen/node_headers) with the Ladybird port's instantos-cc
# (mlibc, LLVM 20's libc++). Each module is copied out of the installed tree
# (pnpm's store) and built in $NATIVE/<name>; the .node files are then what
# vscode-package.sh puts into the app.
#   vscode-native.sh [MODULE...]    VSCODE (~/vscode-port/src), NATIVE (~/vscode-port/native)
# Left out: the Windows-only ones, kerberos (proxy Negotiate auth; needs a
# Kerberos library for Zandex). native-keymap gets a backend of ours (native/).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../.." && pwd)"
: "${PORT:=$HOME/chromium-port}" "${VSCODE:=$HOME/vscode-port/src}" "${NATIVE:=$HOME/vscode-port/native}"
HEADERS="$PORT/src/out/electron/gen/node_headers"
ELECTRON_VERSION=$(cat "$PORT/src/electron/ELECTRON_VERSION" 2>/dev/null || echo 46.0.0-alpha.5)
export PATH="${HOSTNODE:-$HOME/hostnode24}/bin:/usr/lib/llvm-20/bin:$PATH"
[ -e "$tree/tools/ladybird-port/instantos-c++" ] || ln -s instantos-cc "$tree/tools/ladybird-port/instantos-c++"
export CC="$tree/tools/ladybird-port/instantos-cc" CXX="$tree/tools/ladybird-port/instantos-c++"
export ZANDEX=1 LINK="$CXX" AR=llvm-ar RANLIB=llvm-ranlib CC_host=clang CXX_host=clang++
GYP="${HOSTNODE:-$HOME/hostnode24}/lib/node_modules/npm/node_modules/node-gyp/bin/node-gyp.js"

MODULES=("$@")
[ ${#MODULES[@]} -gt 0 ] || MODULES=(@parcel/watcher @vscode/native-watchdog @vscode/spdlog
  @vscode/sqlite3 @vscode/policy-watcher node-pty native-is-elevated native-keymap bufferutil utf-8-validate)
mkdir -p "$NATIVE"
ok=0; failed=()
for m in "${MODULES[@]}"; do
  # pnpm keeps a package's dependencies as links beside it in
  # .pnpm/<pkg>/node_modules: copy that whole folder, links resolved.
  if [ -e "$VSCODE/node_modules/$m" ]; then
    src="$(readlink -f "$VSCODE/node_modules/$m")"
  else
    src="$(ls -d "$VSCODE"/node_modules/.pnpm/"${m//\//+}"@*/node_modules/"$m" | tail -1)"
  fi
  case "$m" in @*/*) nm="$(dirname "$(dirname "$src")")" ;; *) nm="$(dirname "$src")" ;; esac
  work="$NATIVE/${m//\//+}"
  rm -rf "$work"; mkdir -p "$work"; cp -rL "$nm" "$work/node_modules"
  dst="$work/node_modules/$m"
  rm -rf "$dst/build" "$dst/prebuilds"
  python3 "$here/patch-native.py" "$m" "$dst"
  echo "== $m"
  if (cd "$dst" && node "$GYP" rebuild --target="$ELECTRON_VERSION" --nodedir="$HEADERS" \
        --arch=x64 --runtime=electron --build-from-source -j 6 > build.log 2>&1); then
    find "$dst/build/Release" -maxdepth 1 -name "*.node" -printf "   %f %s bytes\n"
    ok=$((ok + 1))
  else
    grep -E "error|Error" "$dst/build.log" | head -8 | sed "s/^/   /"
    failed+=("$m")
  fi
done
echo "vscode-native.sh: $ok built${failed:+, failed: ${failed[*]}}"
[ ${#failed[@]} -eq 0 ]
