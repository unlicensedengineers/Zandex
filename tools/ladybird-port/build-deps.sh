#!/bin/bash
# Ladybird's dependencies for InstantOS, through vcpkg with the x64-instantos
# triplet: all of them, or the named packages and what they need.
#
#   build-deps.sh [PACKAGE...]
#
#   PORT   the work directory: src (Ladybird, the pinned revision) and vcpkg
#          (a checkout at Ladybird's baseline, bootstrapped) are in it, the
#          packages land in installed; ~/ladybird
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../.." && pwd)"
: "${PORT:=$HOME/ladybird}"
export PATH="/opt/tools/bin:/usr/lib/llvm-20/bin:$HOME/.cargo/bin:$PATH"
export MLIBC_ROOT="${MLIBC_ROOT:-$tree/build/mlibc-root}"
export VCPKG_DISABLE_METRICS=1 VCPKG_FORCE_SYSTEM_BINARIES=1
cd "$PORT"
mkdir -p manifest
python3 "$here/make-manifest.py" src/vcpkg.json manifest "$@"
bash "$here/prepare.sh" vcpkg "$PORT/overlay"
vcpkg/vcpkg install --x-manifest-root=manifest --x-install-root="$PORT/installed" \
  --triplet=x64-instantos --host-triplet=x64-linux-release \
  --overlay-triplets="$here/triplets" --overlay-triplets=src/Meta/CMake/vcpkg/release-triplets \
  --overlay-ports="$PORT/overlay" --overlay-ports=src/Meta/CMake/vcpkg/overlay-ports \
  --no-print-usage --clean-buildtrees-after-build --keep-going
