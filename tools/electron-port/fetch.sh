#!/bin/bash
# Sets up Electron's tree on the Chromium port's (hippo ~/chromium-port/src,
# made by tools/chromium-port; the port's edits committed there on a branch).
#   fetch.sh
# Electron v46.0.0-alpha.5 pins Chromium 158.0.8127.0, Node v26.13.0 and nan
# a1b4ba8f; the port's tree is 158.0.8127.107, so a few of Electron's patches
# are already in (skipped) and printing.patch is replaced by our rebase of it
# (patches/printing.patch). Rejects only in macOS/Windows/Android files are
# dropped (am-continue.sh); any other stops with the patch's name.
set -e
here="$(cd "$(dirname "$0")" && pwd)"
PORT="${PORT:-$HOME/chromium-port}"
SRC="$PORT/src"
ELECTRON_TAG=v46.0.0-alpha.5
NODE_TAG=v26.13.0
NAN_COMMIT=a1b4ba8f4bf2f46d2f270dbbb7bc0af482dc3e32

cd "$SRC"
# The port's own edits, as a commit Electron's patches go on top of.
git checkout -q -B instantos
python3 "$here/../chromium-port/patch-chromium.py" "$SRC"
git add -A . ':!out' && git -c user.name=port -c user.email=port@zandex \
    commit -qm "InstantOS port (patch-chromium.py, build.sh copies)" || true
git branch -f instantos-port HEAD   # the Store's chrome builds from here

[ -d electron ] || git clone -q --depth 1 -b "$ELECTRON_TAG" \
    https://github.com/electron/electron.git electron
[ -d third_party/electron_node ] || git clone -q --depth 1 -b "$NODE_TAG" \
    https://github.com/electron/node.git third_party/electron_node
if [ ! -d third_party/nan ]; then
  git clone -q https://github.com/nodejs/nan.git third_party/nan
  git -C third_party/nan checkout -q "$NAN_COMMIT"
fi

# A host Node.js (npm, corepack/yarn) for Electron's build scripts, and its
# node_modules.
HOSTNODE="${HOSTNODE:-$HOME/hostnode}"
if [ ! -x "$HOSTNODE/bin/npm" ]; then
  v=v24.12.0; t=node-$v-linux-x64.tar.xz
  (cd /tmp && curl -fsSLO https://nodejs.org/dist/$v/$t &&
   curl -fsSL https://nodejs.org/dist/$v/SHASUMS256.txt | grep " $t\$" | sha256sum -c &&
   tar xf $t && rm -rf "$HOSTNODE" && mv node-$v-linux-x64 "$HOSTNODE" && rm $t)
  PATH="$HOSTNODE/bin:$PATH" corepack enable --install-directory "$HOSTNODE/bin"
fi
(cd electron && PATH="$HOSTNODE/bin:$PATH" COREPACK_ENABLE_DOWNLOAD_PROMPT=0 yarn install --immutable)

cp "$here/patches/printing.patch" electron/patches/chromium/printing.patch

# Every repo the patches touch commits as Electron's scripts do.
repos=$(python3 -c 'import json
print(" ".join(e["repo"][4:] or "." for e in json.load(open("electron/patches/config.json"))))' | sed 's#^src$#.#')
for r in . $repos; do
  [ -e "$r/.git" ] || continue
  git -C "$r" config user.name "Electron Scripts"
  git -C "$r" config user.email scripts@electron
done

cd "$PORT"
ELECTRON_USE_THREE_WAY_MERGE_FOR_PATCHES=1 \
    python3 src/electron/script/apply_all_patches.py src/electron/patches/config.json || true

# Finish whatever `git am` stopped.
cd "$SRC"
for r in . $repos; do
  [ -e "$r/.git" ] || continue
  if (cd "$r" && [ -d "$(git rev-parse --git-path rebase-apply)" ]); then
    bash "$here/am-continue.sh" "$SRC/$r"
  fi
done
echo "fetch.sh: tree ready; build with tools/electron-port/build.sh"
