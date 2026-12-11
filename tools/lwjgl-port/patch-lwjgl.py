#!/usr/bin/env python3
"""Source fixes for LWJGL's natives on Zandex (tools/build-lwjgl.sh).

Each is idempotent (skipped when already applied), named, and small.
  python3 patch-lwjgl.py LWJGL_SOURCE_DIR
"""
import sys
from pathlib import Path

ROOT = Path(sys.argv[1])
applied = []


def fix(name, rel, old, new, optional=False):
    path = ROOT / rel
    if not path.exists():
        if optional:
            return
        raise SystemExit(f"{name}: no {rel}")
    text = path.read_text(encoding="utf-8")
    if new in text:
        return
    if text.count(old) != 1:
        if optional:
            return
        raise SystemExit(f"{name}: expected one match in {rel}")
    path.write_text(text.replace(old, new), encoding="utf-8")
    applied.append(name)


import re

# No io_uring on Zandex: core is built without its liburing (which needs
# Linux's syscall numbers and kernel types) and without the LibURing JNI code.
# Minecraft never uses org.lwjgl.system.linux.liburing.
BUILD = "config/linux/build.xml"
path = ROOT / BUILD
text = path.read_text(encoding="utf-8")
if "zandex: no liburing" not in text:
    new = re.sub(r'(<build module="core"[^>]*>\s*)<beforeCompile>.*?</beforeCompile>',
                 r'\1<!-- zandex: no liburing -->', text, count=1, flags=re.S)
    new = new.replace('<include name="${src.generated}/${platform}/*.c"/>',
                      '<include name="${src.generated}/${platform}/*.c"/>\n'
                      '                    <exclude name="${src.generated}/${platform}/*liburing*.c"/>', 1)
    if new.count("zandex: no liburing") != 1 or "*liburing*.c" not in new:
        raise SystemExit("no-liburing: core's build block not found")
    path.write_text(new, encoding="utf-8")
    applied.append("no-liburing")

print("patch-lwjgl: " + (", ".join(applied) if applied else "nothing to do"))
