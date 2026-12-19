#!/bin/bash
# Makes the Store item "code-oss" (an app: /Apps/Code) on hippo: our Electron
# (build.sh) as stuff/lib/code-oss/code-oss with Code - OSS's app
# (gulp vscode-linux-x64-min) beside it, its native modules ours
# (vscode-native.sh), ripgrep ours (build-ripgrep.sh), product.json pointing
# the extension gallery at Open VSX; stuff/bin/code (the flags, the GPU choice,
# first-start settings), the Chromium bundle's fonts. Depends on libcxx (the
# native modules load libc++). Lands in OUT (/root/store-items), or with
# BUNDLE_ONLY=DIR just the bundle folder in DIR (stage-vscode.sh).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../.." && pwd)"
: "${PORT:=$HOME/chromium-port}" "${OUT:=/root/store-items}" "${ITEM_REV:=1}"
: "${VSCODE_PKG:=$HOME/vscode-port/VSCode-linux-x64}" "${NATIVE:=$HOME/vscode-port/native}" "${RG:=$HOME/vscode-port/rg}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
B="$PORT/src/out/electron"; CR="$PORT/src/out/instantos"
version="$(sed -n 's/^  "version": "\(.*\)",$/\1/p' "$VSCODE_PKG/resources/app/package.json" | head -1)"

if [ -n "${BUNDLE_ONLY:-}" ]; then item=""; bundle="$BUNDLE_ONLY"; rm -rf "$bundle"
else item="$OUT/code-oss"; rm -rf "$item"; bundle="$item/files/Code"; fi
stuff="$bundle/stuff"; lib="$stuff/lib/code-oss"
mkdir -p "$stuff/bin" "$lib/locales" "$stuff/share/fonts" "$stuff/share/doc"
cp "$here/bundle/app.json" "$bundle/app.json"
cp "$tree/assets/icons/code.svg" "$bundle/code.svg"
"$tree/tools/ladybird-port/instantos-cc" -O2 -o "$bundle/code.app" "$tree/outside/iUserApps/bundle-launcher/launcher.c"
llvm-strip "$bundle/code.app"
install -m 755 "$here/bundle/code" "$stuff/bin/code"

# Electron
llvm-strip -o "$lib/code-oss" "$B/electron"
for f in icudtl.dat snapshot_blob.bin v8_context_snapshot.bin resources.pak \
         chrome_100_percent.pak chrome_200_percent.pak vk_swiftshader_icd.json; do
  [ -f "$B/$f" ] && cp "$B/$f" "$lib/"
done
for so in "$B"/*.so "$B"/*.so.1; do
  [ -f "$so" ] && head -c4 "$so" | grep -q ELF && llvm-strip -o "$lib/${so##*/}" "$so"
done
cp "$B"/locales/*.pak "$lib/locales/"

# The app, with our native modules and ripgrep
mkdir -p "$lib/resources"
cp -a "$VSCODE_PKG/resources/app" "$lib/resources/app"
app="$lib/resources/app"; unpacked="$app/node_modules.asar.unpacked"
for built in "$NATIVE"/*/node_modules; do
  name="$(basename "$(dirname "$built")")"; m="${name//+//}"
  for f in "$built/$m"/build/Release/*.node; do
    [ -f "$f" ] || continue
    mkdir -p "$unpacked/$m/build/Release"
    llvm-strip -o "$unpacked/$m/build/Release/${f##*/}" "$f"
  done
done
install -m 755 "$RG" "$unpacked/@vscode/ripgrep-universal/bin/linux-x64/rg"
# glibc-only modules with no Zandex build (require() then fails cleanly), and
# the other platforms' ripgreps
rm -rf "$unpacked"/kerberos "$unpacked"/windows-foreground-love \
       "$unpacked"/@vscode/os-proxy-resolver-linux-x64-gnu "$unpacked"/@vscode/deviceid \
       "$unpacked"/@microsoft/copilot-sdk-linux-x64 \
       "$app"/extensions/microsoft-authentication/dist/msal-node-runtime.node \
       "$app"/extensions/ms-vscode.js-debug/src/*.node
find "$unpacked/@vscode/ripgrep-universal/bin" -mindepth 1 -maxdepth 1 ! -name linux-x64 -exec rm -rf {} +
# Extensions from Open VSX (Microsoft's marketplace is for its own builds only)
python3 - "$app/product.json" <<'PY'
import json, sys
p = sys.argv[1]
d = json.load(open(p))
d["extensionsGallery"] = {
    "serviceUrl": "https://open-vsx.org/vscode/gallery",
    "itemUrl": "https://open-vsx.org/vscode/item",
    "latestUrlTemplate": "https://open-vsx.org/vscode/gallery/{publisher}/{name}/latest",
    "controlUrl": "",
    "resourceUrlTemplate": "https://open-vsx.org/vscode/unpkg/{publisher}/{name}/{version}/{path}",
}
d["linkProtectionTrustedDomains"] = ["https://open-vsx.org"]
json.dump(d, open(p, "w"), indent="\t")
PY

cp "$tree/tools/chromium-port/bundle/fonts.conf" "$stuff/share/fonts.conf"
for f in Arimo Tinos Cousine; do cp "$CR/test_fonts/$f"-*.ttf "$stuff/share/fonts/"; done
cp "$VSCODE_PKG/resources/app/LICENSE.txt" "$stuff/share/doc/LICENSE.txt"
cp "$VSCODE_PKG/LICENSES.chromium.html" "$stuff/share/doc/" 2>/dev/null || true

find "$bundle" -type d -exec chmod 755 {} +
chmod 755 "$bundle/code.app" "$stuff/bin/code" "$lib/code-oss" "$unpacked/@vscode/ripgrep-universal/bin/linux-x64/rg"
[ -z "$item" ] && { du -sh "$bundle"; exit 0; }
cat > "$item/meta" <<META
kind=app
name=Code - OSS
version=$version-$ITEM_REV
summary=VS Code built from its open source: an editor for code
description=Code - OSS $version, the open source VS Code is made from, on Electron: the editor with IntelliSense for many languages, Quick Open and search across a folder, the integrated terminal, Git, debugging and extensions from Open VSX. It draws with the Intel GPU when the system has one. Not yet: file dialogs (open folders from the Files app or the terminal), watching files for changes made outside it (it rereads them), Microsoft's own extensions and Copilot.
category=Developer tools
publisher=Microsoft and the VS Code contributors
license=MIT
icon=code
tone=blue
depends=libcxx
META
du -sh "$item"
