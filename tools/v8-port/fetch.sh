#!/bin/bash
# Gets V8 (branch 13.6, the one Node.js 24 uses) and what its build needs (GN,
# its clang for the host tools, the host sysroot) into $PORT (default ~/v8-port).
set -e
PORT="${PORT:-$HOME/v8-port}"
BRANCH="${V8_BRANCH:-13.6}"
mkdir -p "$PORT"; cd "$PORT"
[ -d depot_tools ] || git clone --depth 1 https://chromium.googlesource.com/chromium/tools/depot_tools.git
export PATH="$PORT/depot_tools:$PATH"
cat > .gclient <<END
solutions = [{
  "name": "v8",
  "url": "https://chromium.googlesource.com/v8/v8.git@refs/branch-heads/$BRANCH",
  "deps_file": "DEPS",
  "managed": False,
  "custom_deps": {},
}]
END
gclient sync --no-history --with_branch_heads -D
git -C v8 log --oneline -1
