#!/usr/bin/env python3
"""Print the disks-suite manifest lines for one file system tree.

    manifest.py --mount /XTDrives/NAME --fs TYPE [--extra-dir NAME]... TREE

TREE is the file system's contents as the host sees them (a source tree, a
read-back copy or a read-only mount). Output (UTF-8, tab-separated):

    M  /XTDrives/NAME  TYPE          the mount the kernel must make
    D  PATH  COUNT              a directory and its number of entries without
                                "." and ".." (-1: not checked, the fs root,
                                where a driver may list metadata files)
    PATH  SIZE  SHA256          a regular file (a symlink to a regular file too,
                                when its target has no "..": opening follows it)
    L  PATH  TARGET             a symbolic link and what readlink must return

--extra-dir adds an empty directory the tree does not show but the file system
has (ext4's lost+found when TREE is the mke2fs -d source).
"""
import argparse
import hashlib
import os
import sys

MAX_PATH = 250  # the kernel copies paths into 256-byte buffers


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            b = f.read(1 << 20)
            if not b:
                break
            h.update(b)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mount", required=True)
    ap.add_argument("--fs", required=True)
    ap.add_argument("--extra-dir", action="append", default=[])
    ap.add_argument("tree")
    a = ap.parse_args()

    tree = os.fsencode(a.tree)
    mount = os.fsencode(a.mount)
    out = []

    def emit(*fields):
        out.append(b"\t".join(f if isinstance(f, bytes) else str(f).encode() for f in fields))

    def check_len(p):
        if len(p) > MAX_PATH:
            sys.exit("manifest.py: path too long for the kernel (%d bytes): %r" % (len(p), p))

    emit(b"M", mount, a.fs.encode())
    emit(b"D", mount, -1)
    for extra in a.extra_dir:
        emit(b"D", mount + b"/" + os.fsencode(extra), 0)

    for dirpath, dirnames, filenames in os.walk(tree, followlinks=False):
        dirnames.sort()
        rel = os.path.relpath(dirpath, tree)
        base = mount if rel == b"." else mount + b"/" + rel
        if rel != b".":
            check_len(base)
            emit(b"D", base, len(os.listdir(dirpath)))
        names = sorted(filenames) + sorted(d for d in dirnames if os.path.islink(os.path.join(dirpath, d)))
        for name in names:
            host = os.path.join(dirpath, name)
            path = base + b"/" + name
            check_len(path)
            st = os.lstat(host)
            if os.path.islink(host):
                target = os.readlink(host)
                emit(b"L", path, target)
                if b".." not in target and os.path.isfile(host):
                    emit(path, os.stat(host).st_size, sha256(host).encode())
            elif os.path.isfile(host):
                emit(path, st.st_size, sha256(host).encode())
            else:
                sys.exit("manifest.py: unexpected file type: %r" % host)

    sys.stdout.buffer.write(b"\n".join(out) + b"\n")


if __name__ == "__main__":
    main()
