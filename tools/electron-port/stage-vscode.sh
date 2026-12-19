#!/bin/bash
# The root disk for the VS Code check: the Code - OSS bundle at /Apps/Code as
# the Store installs it (make-vscode-item.sh BUNDLE_ONLY), its dependency
# libcxx in /usr/lib, and a project in /root/project.
#   stage-vscode.sh ROOT
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
tree="$(cd "$here/../.." && pwd)"
root="$1"
rm -rf "$root"; mkdir -p "$root/Apps" "$root/usr/lib" "$root/root/project"
BUNDLE_ONLY="$root/Apps/Code" bash "$here/make-vscode-item.sh"
for l in libc++.so.1 libc++abi.so.1 libunwind.so.1; do
  llvm-strip -o "$root/usr/lib/$l" "$(readlink -f "$tree/build/mlibc-root/lib/$l")"
done
printf '#include <stdio.h>\n\nint main(void) {\n    printf("hello from Zandex\\n");\n    return 0;\n}\n' > "$root/root/project/hello.c"
printf '# A project\n\nOpened by VS Code on Zandex.\n' > "$root/root/project/README.md"
# A second folder for the file dialog's checks (Open Folder, Save As).
mkdir -p "$root/root/other"
printf 'marker\n' > "$root/root/other/marker.txt"
