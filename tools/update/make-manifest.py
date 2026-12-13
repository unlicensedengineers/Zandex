#!/usr/bin/env python3
"""Writes the system tree's manifest (plans/update-service.md, "Deltas"):
every file an installed Zandex gets from the image, by SHA-256, as the
update service compares them.

    make-manifest.py ENTRIES VERSION_FILE OUT

ENTRIES is build/initrd-entries.txt (initrd/path:host/path per line); the
tree is what instant-install copies: bin/ lib/ include/ netsurf/ System/ Apps/.
VERSION_FILE is build/system-version (version=, channel=). The output is
written only when it changed, so the initrd is not repacked for nothing.

    zandex-manifest 1
    version V
    channel C
    f SHA256 SIZE MODE PATH
"""
import hashlib
import os
import sys

TREES = ("bin/", "lib/", "include/", "netsurf/", "System/", "Apps/")
SKIP = ("System/manifest",)


def mode_of(path):
    with open(path, "rb") as f:
        head = f.read(4)
    return "755" if head == b"\x7fELF" or head[:2] == b"#!" else "644"


def main():
    entries_file, version_file, out = sys.argv[1:4]
    meta = {}
    for line in open(version_file, encoding="utf8"):
        if "=" in line:
            k, v = line.rstrip("\n").split("=", 1)
            meta[k] = v
    files = {}
    for line in open(entries_file, encoding="utf8"):
        line = line.strip()
        if not line or ":" not in line:
            continue
        dest, host = line.split(":", 1)
        if not dest.startswith(TREES) or dest in SKIP:
            continue
        if dest.startswith("lib/install/") and dest.endswith(".tar.gz"):
            continue  # the toolchain and Ladybird come from the Store
        files[dest] = host  # the last entry for a name wins, as in mkInitrd
    lines = ["zandex-manifest 1", "version " + meta["version"], "channel " + meta["channel"]]
    for dest in sorted(files):
        host = files[dest]
        h = hashlib.sha256()
        with open(host, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                h.update(chunk)
        lines.append("f %s %d %s %s" % (h.hexdigest(), os.path.getsize(host), mode_of(host), dest))
    text = "\n".join(lines) + "\n"
    try:
        if open(out, encoding="utf8").read() == text:
            return
    except OSError:
        pass
    with open(out + ".new", "w", encoding="utf8", newline="\n") as f:
        f.write(text)
    os.replace(out + ".new", out)


if __name__ == "__main__":
    main()
