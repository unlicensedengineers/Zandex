#!/usr/bin/env python3
"""Lays out an installed Zandex root for tools/run-update-check.sh: every
file of build/system-manifest from the image (build/initrd-entries.txt),
System/manifest itself and /.installed, so the kernel uses the disk's /bin
and applies updates to it.

    stage-installed.py BUILD STAGE
"""
import os
import shutil
import sys

build, stage = sys.argv[1:3]
hosts = {}
for line in open(os.path.join(build, "initrd-entries.txt"), encoding="utf8"):
    line = line.strip()
    if ":" in line:
        dest, host = line.split(":", 1)
        hosts[dest] = host
count = 0
for line in open(os.path.join(build, "system-manifest"), encoding="utf8"):
    parts = line.rstrip("\n").split(" ", 4)
    if parts[0] != "f":
        continue
    dest = os.path.join(stage, parts[4])
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    shutil.copyfile(hosts[parts[4]], dest)
    os.chmod(dest, int(parts[3], 8))
    count += 1
shutil.copyfile(os.path.join(build, "system-manifest"), os.path.join(stage, "System", "manifest"))
open(os.path.join(stage, ".installed"), "w").write("update-check\n")
print("installed root: %d files" % count)
