#!/usr/bin/env python3
"""Source fixes for VS Code's native modules on Zandex (vscode-native.sh runs
it on each module's copy): patch-native.py MODULE DIR."""
import os, sys

module, root = sys.argv[1], sys.argv[2]

def edit(rel, old, new):
    p = os.path.join(root, rel)
    s = open(p).read()
    if new in s:
        return
    if s.count(old) != 1:
        sys.exit(f"patch-native: {module}: {rel}: {old[:50]!r} found {s.count(old)} times")
    open(p, "w").write(s.replace(old, new))

if module == "node-pty":
    # No raw getdents64 in mlibc: walk /proc/self/fd with readdir.
    edit("src/unix/pty.cc", """  int dir = open("/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (dir != -1) {
    alignas(linux_dirent64) char buf[4096];
    long n;
    while ((n = syscall(SYS_getdents64, dir, buf, sizeof(buf))) > 0) {
      for (long offset = 0; offset < n;) {
        const linux_dirent64 *entry = reinterpret_cast<const linux_dirent64 *>(buf + offset);
        offset += entry->d_reclen;
        int fd = atoi(entry->d_name);
        if (fd > 2)
          SetCloseOnExec(fd);
      }
    }
    close(dir);
    if (n == 0)
      return;
  }""", """#if defined(__instantos__) || !defined(SYS_getdents64)
  if (DIR *dir = opendir("/proc/self/fd")) {
    int self = dirfd(dir);
    while (struct dirent *entry = readdir(dir)) {
      int fd = atoi(entry->d_name);
      if (fd > 2 && fd != self)
        SetCloseOnExec(fd);
    }
    closedir(dir);
    return;
  }
#else
  int dir = open("/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (dir != -1) {
    alignas(linux_dirent64) char buf[4096];
    long n;
    while ((n = syscall(SYS_getdents64, dir, buf, sizeof(buf))) > 0) {
      for (long offset = 0; offset < n;) {
        const linux_dirent64 *entry = reinterpret_cast<const linux_dirent64 *>(buf + offset);
        offset += entry->d_reclen;
        int fd = atoi(entry->d_name);
        if (fd > 2)
          SetCloseOnExec(fd);
      }
    }
    close(dir);
    if (n == 0)
      return;
  }
#endif""")
    edit("src/unix/pty.cc", "#include <fcntl.h>\n", "#include <fcntl.h>\n#include <dirent.h>\n")
    # openpty/forkpty are in mlibc's libc; its libutil.so is an empty stub the
    # image does not carry.
    edit("binding.gyp", """            ['OS=="mac" or OS=="solaris"', {""", """            ['OS=="mac" or OS=="solaris" or "<!(echo ${ZANDEX:-})"=="1"', {""")

if module == "native-keymap":
    # Zandex's own backend (US, the one layout) instead of X11/Wayland's.
    import shutil
    shutil.copy(os.path.join(os.path.dirname(os.path.abspath(__file__)), "native", "keyboard_zandex.cc"),
                os.path.join(root, "src", "keyboard_zandex.cc"))
    edit("binding.gyp", """        ['OS=="linux"', {
          "sources": [
            "deps/chromium/x/keysym_to_unicode.cc",
            "src/keyboard_x.cc"
          ],""", """        ['OS=="linux" and "<!(echo ${ZANDEX:-})"=="1"', {
          "sources": [
            "src/keyboard_zandex.cc"
          ]
        }],
        ['OS=="linux" and "<!(echo ${ZANDEX:-})"!="1"', {
          "sources": [
            "deps/chromium/x/keysym_to_unicode.cc",
            "src/keyboard_x.cc"
          ],""")
