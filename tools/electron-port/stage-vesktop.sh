#!/bin/bash
# The root disk for the Vesktop check: the bundle at /Apps/Vesktop as the
# Store installs it (make-vesktop-item.sh BUNDLE_ONLY).
#   stage-vesktop.sh ROOT
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$1"
rm -rf "$root"; mkdir -p "$root/Apps" "$root/root"
BUNDLE_ONLY="$root/Apps/Vesktop" bash "$here/make-vesktop-item.sh"
