#!/usr/bin/env python3
"""Build the Store's served tree from item folders and sign the catalog.

  publish.py --items DIR --out ROOT --key signing.key

Each item is DIR/<id>/ with:
  meta    key=value lines: kind (app|package|theme|wallpaper|driver), name, version,
          summary, description, category, publisher, license, icon, tone,
          depends=a,b  devices=10ec:8125,...  restart=1
  files/  what gets unpacked into the kind's folder on the PC:
          app -> /Apps (so files/<Name>/app.json ...), package -> /usr (files/bin/x),
          theme -> /System/Themes, wallpaper -> /System/Assets/backgrounds, driver -> /drivers

Writes ROOT/pkg/<id>-<version>.tar.gz, ROOT/catalog (serial = the time) and
ROOT/catalog.sig (Ed25519, by openssl). Checks every dependency exists and
that none goes in a circle. Archives are made the same way each time (sorted,
no times or owners), so an unchanged item keeps its checksum.
"""
import argparse
import gzip
import hashlib
import io
import os
import re
import subprocess
import sys
import tarfile
import time

KINDS = ("app", "package", "theme", "wallpaper", "driver")
FIELDS = ("kind", "name", "version", "summary", "description", "category", "publisher", "license",
          "icon", "tone", "depends", "devices", "restart")
ID = re.compile(r"^[a-z0-9][a-z0-9+._-]{0,63}$")


def read_meta(path):
    meta = {}
    with open(path, encoding="utf-8") as f:
        for number, line in enumerate(f, 1):
            line = line.rstrip("\n")
            if not line.strip() or line.startswith("#"):
                continue
            if "=" not in line:
                sys.exit("%s:%d: expected key=value" % (path, number))
            key, value = line.split("=", 1)
            key = key.strip()
            if key not in FIELDS:
                sys.exit("%s:%d: unknown key %s" % (path, number, key))
            meta[key] = value.strip()
    return meta


def pack(files_dir, target):
    """A reproducible tar.gz of files_dir's contents; returns the unpacked size."""
    total = 0
    raw = io.BytesIO()
    with tarfile.open(fileobj=raw, mode="w", format=tarfile.GNU_FORMAT) as tar:
        for root, dirs, files in os.walk(files_dir):
            dirs.sort()
            for name in sorted(dirs) + sorted(files):
                full = os.path.join(root, name)
                arc = os.path.relpath(full, files_dir).replace(os.sep, "/")
                info = tar.gettarinfo(full, arc)
                info.uid = info.gid = 0
                info.uname = info.gname = ""
                info.mtime = 0
                if info.isdir():
                    info.mode = 0o755
                    tar.addfile(info)
                elif info.issym():
                    tar.addfile(info)
                elif info.isfile():
                    executable = (info.mode & 0o111) or arc.endswith(".app") or "/bin/" in "/" + arc
                    info.mode = 0o755 if executable else 0o644
                    total += info.size
                    with open(full, "rb") as f:
                        tar.addfile(info, f)
    with open(target, "wb") as out:
        with gzip.GzipFile(filename="", mode="wb", fileobj=out, mtime=0) as gz:
            gz.write(raw.getvalue())
    return total


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--items", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--key", required=True)
    args = parser.parse_args()

    items = {}
    for item in sorted(os.listdir(args.items)):
        folder = os.path.join(args.items, item)
        if not os.path.isfile(os.path.join(folder, "meta")):
            continue
        if not ID.match(item):
            sys.exit("%s: ids are lower case letters, digits and + . _ -" % item)
        meta = read_meta(os.path.join(folder, "meta"))
        for need in ("kind", "name", "version", "summary"):
            if not meta.get(need):
                sys.exit("%s/meta: %s is missing" % (item, need))
        if meta["kind"] not in KINDS:
            sys.exit("%s/meta: kind is one of %s" % (item, ", ".join(KINDS)))
        if not os.path.isdir(os.path.join(folder, "files")):
            sys.exit("%s: no files/ folder" % item)
        meta["deps"] = [d.strip() for d in meta.get("depends", "").split(",") if d.strip()]
        items[item] = meta

    # Dependencies: all there, no circles.
    for item, meta in items.items():
        for dep in meta["deps"]:
            if dep not in items:
                sys.exit("%s depends on %s, which is not an item" % (item, dep))
    state = {}

    def visit(item, chain):
        if state.get(item) == 2:
            return
        if state.get(item) == 1:
            sys.exit("a dependency circle: %s" % " -> ".join(chain + [item]))
        state[item] = 1
        for dep in items[item]["deps"]:
            visit(dep, chain + [item])
        state[item] = 2

    for item in items:
        visit(item, [])

    os.makedirs(os.path.join(args.out, "pkg"), exist_ok=True)
    lines = ["# InstantOS Store catalog 1", "serial=%d" % int(time.time())]
    for item, meta in items.items():
        name = "%s-%s.tar.gz" % (item, meta["version"])
        target = os.path.join(args.out, "pkg", name)
        installed = pack(os.path.join(args.items, item, "files"), target + ".new")
        os.replace(target + ".new", target)
        with open(target, "rb") as f:
            data = f.read()
        lines.append("[%s]" % item)
        for key in FIELDS:
            if meta.get(key):
                lines.append("%s=%s" % (key, meta[key]))
        lines += ["file=pkg/" + name, "size=%d" % len(data), "installed=%d" % installed,
                  "sha256=" + hashlib.sha256(data).hexdigest()]
    catalog = os.path.join(args.out, "catalog")
    with open(catalog + ".new", "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    subprocess.run(["openssl", "pkeyutl", "-sign", "-inkey", args.key, "-rawin", "-in", catalog + ".new",
                    "-out", catalog + ".sig.new"], check=True)
    # The signature first: a client that gets the old catalog with the new
    # signature refuses it and keeps what it has.
    os.replace(catalog + ".sig.new", catalog + ".sig")
    os.replace(catalog + ".new", catalog)
    print("published %d items to %s" % (len(items), args.out))


if __name__ == "__main__":
    main()
