#!/bin/bash
# Makes the Store items of Node.js from the cross build (on hippo):
#   libcxx  the C++ runtime Node.js is linked against (libc++, libc++abi, libunwind)
#   node    node, npm and npx; depends on libcxx
# Item folders (meta + files/, relative to /usr or ~/.local) land in OUT, by
# default /root/store-items, from where tools/store/publish.py takes them.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../.." && pwd)"
: "${PORT:=$HOME/node-port}" "${NODE_VERSION:=24.23.0}" "${OUT:=/root/store-items}" "${LLVM_VERSION:=20.1.2}"
MLIBC_ROOT="${MLIBC_ROOT:-$tree/build/mlibc-root}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
src="$PORT/node-v$NODE_VERSION"

item="$OUT/libcxx"; rm -rf "$item"; mkdir -p "$item/files/lib"
for lib in libc++.so.1 libc++abi.so.1 libunwind.so.1; do
  llvm-strip -o "$item/files/lib/$lib" "$MLIBC_ROOT/lib/$lib"
done
cat > "$item/meta" <<META
kind=package
name=C++ runtime (libc++)
version=$LLVM_VERSION
summary=The shared C++ library programs from the Store are linked against
description=LLVM's libc++ $LLVM_VERSION, libc++abi and libunwind as shared libraries. Programs built with clang for InstantOS, such as Node.js, load them; the Store installs this by itself with the first of them.
category=Libraries
publisher=The LLVM Project
license=Apache 2.0 with LLVM exceptions
icon=code
tone=grey
META

item="$OUT/node"; rm -rf "$item"; mkdir -p "$item/files/bin" "$item/files/lib/node_modules" "$item/files/share/doc/node"
llvm-strip -o "$item/files/bin/node" "$src/out/Release/node"
cp -a "$src/deps/npm" "$item/files/lib/node_modules/npm"
rm -rf "$item/files/lib/node_modules/npm"/{docs,man,test,tap-snapshots} "$item/files/lib/node_modules/npm/bin"/*.cmd "$item/files/lib/node_modules/npm/bin"/*.ps1
for tool in npm npx; do
  # Beside node wherever the item is installed (/usr/bin or ~/.local/bin).
  printf '#!/bin/sh\nd=${0%%/*}\nexec "$d/node" "$d/../lib/node_modules/npm/bin/%s-cli.js" "$@"\n' "$tool" > "$item/files/bin/$tool"
  chmod 755 "$item/files/bin/$tool"
done
cp "$src/LICENSE" "$item/files/share/doc/node/LICENSE"
npm_version="$(sed -n 's/^  "version": "\(.*\)",$/\1/p' "$src/deps/npm/package.json" | head -1)"
cat > "$item/meta" <<META
kind=package
name=Node.js
version=$NODE_VERSION
summary=The JavaScript runtime, with npm
description=Node.js $NODE_VERSION (V8 13.6) for the terminal: node runs JavaScript and WebAssembly with files, child processes, worker threads, TCP, HTTP and HTTPS; npm $npm_version and npx get packages from the npm registry. Not there yet: fs.watch.
category=Languages
publisher=OpenJS Foundation
license=MIT
icon=code
tone=green
depends=libcxx
META
find "$OUT/libcxx" "$OUT/node" -type d -exec chmod 755 {} +
find "$OUT/libcxx" "$OUT/node" -type f ! -path '*/files/bin/*' -exec chmod 644 {} +
chmod 755 "$OUT/node/files/bin/node"
du -sh "$OUT/libcxx" "$OUT/node"
