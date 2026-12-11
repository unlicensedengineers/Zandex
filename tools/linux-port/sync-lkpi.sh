#!/usr/bin/env bash
# Copies this work's files to hippo's ~/InstantOS-lkpi (the Linux-driver tree),
# CRLF stripped. Run from Git Bash at the repository's root.
set -euo pipefail
cd "$(dirname "$0")/../.."
FILES=(CMakeLists.txt modules/linuxkpi modules/linux-8139too tools/linux-port include/idrv/idrv.h
       include/drivers/modules/module_loader.hpp src/drivers/modules src/cpu/syscall/net.cpp)
for extra in modules/linux-* src/cpu/syscall/netlink*.cpp src/cpu/syscall/socket.cpp include/cpu/syscall/syscall.hpp \
             "$@"; do
    [ -e "$extra" ] && FILES+=("$extra")
done
tar cf - "${FILES[@]}" | ssh hippo 'cd ~/InstantOS-lkpi && tar xf - && find '"${FILES[*]}"' -type f \( -name "*.c" -o -name "*.h" -o -name "*.cpp" -o -name "*.hpp" -o -name "*.cmake" -o -name "*.sh" -o -name "*.txt" -o -name "*.py" \) -exec sed -i "s/\r$//" {} +'
