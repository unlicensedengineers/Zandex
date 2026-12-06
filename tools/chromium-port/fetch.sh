#!/bin/bash
# Gets Chromium's source at one release tag, without history, and what its
# build downloads (its clang and Rust, GN, the host sysroot) into $PORT
# (default ~/chromium-port). About 40 GB and some hours; run it on hippo with
# nohup setsid. Running it again continues.
set -e
PORT="${PORT:-$HOME/chromium-port}"
VERSION="${CHROMIUM_VERSION:-158.0.8127.107}"     # Linux stable on 2026-12-04
mkdir -p "$PORT"; cd "$PORT"
[ -d depot_tools ] || git clone --depth 1 https://chromium.googlesource.com/chromium/tools/depot_tools.git
export PATH="$PORT/depot_tools:$PATH" DEPOT_TOOLS_UPDATE=0
cat > .gclient <<END
solutions = [{
  "name": "src",
  "url": "https://chromium.googlesource.com/chromium/src.git@refs/tags/$VERSION",
  "deps_file": "DEPS",
  "managed": False,
  "custom_deps": {},
  "custom_vars": {
    "checkout_nacl": False,
    "checkout_pgo_profiles": False,
    "checkout_telemetry_dependencies": False,
    "generate_location_tags": False,
  },
}]
target_os = ["linux"]
END
gclient sync --no-history --nohooks -D --jobs 8
gclient runhooks
git -C src log --oneline -1
du -sh src
echo CHROMIUM_FETCH_DONE
