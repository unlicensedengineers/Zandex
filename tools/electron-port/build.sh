#!/bin/bash
# Cross-builds Electron for Zandex on the Chromium port's tree (hippo
# ~/chromium-port/src), with tools/chromium-port/build.sh's toolchain and
# arguments plus Electron's (electron/build/args/all.gn).
#
#   build.sh [TARGET...]      default: electron
#   OUT (out/electron), JOBS, KEEP, GEN_ONLY as tools/chromium-port/build.sh
#
# The tree: Electron v46.0.0-alpha.5 (Chromium 158.0.8127.0, Node v26.13.0) in
# src/electron, Node in src/third_party/electron_node, nan in
# src/third_party/nan, Electron's patches applied over the port's own commit
# (tools/electron-port/fetch.sh).
set -e
here="$(cd "$(dirname "$0")" && pwd)"
PORT="${PORT:-$HOME/chromium-port}"
export CR_SRC="$PORT/src"   # Electron's tree (Chromium's own is src-chrome)
ALL="$PORT/src/electron/build/args/all.gn"
# Electron's build runs npm/yarn scripts: a host Node.js with npm and corepack
# (fetch.sh puts one in ~/hostnode).
# Node's config.gypi step runs `gn args`: the tree's gn.
export PATH="${HOSTNODE:-$HOME/hostnode}/bin:$PORT/src/buildtools/linux64:$PATH"

# all.gn without what the port's arguments already set, and with a fixed V8
# embedder string instead of its exec_script fingerprint.
extra=$(python3 - "$ALL" <<'PY'
import re, sys
text = open(sys.argv[1]).read()
text = re.sub(r'_v8_embedder_override = .*?\n}\n', '', text, flags=re.S)
skip = {"proprietary_codecs", "ffmpeg_branding", "is_cfi", "use_qt5", "use_qt6", "enable_widevine"}
out = []
for line in text.splitlines():
    m = re.match(r'\s*([a-z_0-9]+)\s*=', line)
    if m and m.group(1) in skip:
        continue
    out.append(line)
print("\n".join(out))
PY
)
python3 "$here/patch-electron.py" "$PORT/src"
python3 "$here/../node-port/patch-node.py" "$PORT/src/third_party/electron_node"

export OUT="${OUT:-out/electron}"
export CR_EXTRA_ARGS="$extra
v8_embedder_string = \"-electron.0\"
electron_js2c_toolchain = \"//build/toolchain/linux:clang_x64\"
enable_widevine = false
is_component_ffmpeg = true
${ELECTRON_EXTRA_ARGS:-}"
[ $# -gt 0 ] || set -- electron
exec "$here/../chromium-port/build.sh" "$@"
