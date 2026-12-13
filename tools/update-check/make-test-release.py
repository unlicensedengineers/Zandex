#!/usr/bin/env python3
"""A fake pkg.zandex.org/releases for tools/run-update-check.sh: release B
made from the built image's tree (release A, build/system-manifest) with
some files changed, one added and one removed, signed with a test key.

    make-test-release.py BUILD OUT KEY.pem ZSTD

OUT/good/   updates.json (+.sig), B/manifest, objects/, patches/
OUT/badsig/ the same list, changed after signing
OUT/old/    a correctly signed list with a lower serial
OUT/expect  "PATH SHA256" of what B stages, for the guest to compare
"""
import gzip
import hashlib
import json
import os
import shutil
import subprocess
import sys

build, out, key, zstd = sys.argv[1:5]
VERSION_B = "0.1.0-test.2"
SERIAL = 1_900_000_000


def sha(data):
    return hashlib.sha256(data).hexdigest()


def sign(path):
    subprocess.run(["openssl", "pkeyutl", "-sign", "-rawin", "-inkey", key, "-in", path, "-out", path + ".sig"], check=True)


hosts = {}
for line in open(os.path.join(build, "initrd-entries.txt"), encoding="utf8"):
    line = line.strip()
    if ":" in line:
        dest, host = line.split(":", 1)
        hosts[dest] = host

files = {}   # path -> (sha, size, mode)
for line in open(os.path.join(build, "system-manifest"), encoding="utf8"):
    parts = line.rstrip("\n").split(" ", 4)
    if parts[0] == "f":
        files[parts[4]] = (parts[1], int(parts[2]), parts[3])

shutil.rmtree(out, ignore_errors=True)
good = os.path.join(out, "good")
os.makedirs(os.path.join(good, VERSION_B))
os.makedirs(os.path.join(good, "objects"))
os.makedirs(os.path.join(good, "patches"))
work = os.path.join(out, "work")
os.makedirs(work)

new = {}
# 1. a big file changed a little: the guest must use the patch
old_map = open(hosts["bin/kernel.map"], "rb").read()
new["bin/kernel.map"] = old_map + b"\n# changed by release B\n"
# 2. a small file replaced: a whole object
new["System/Themes/Aster.json"] = open(hosts["System/Themes/Aster.json"], "rb").read() + b"\n"
# 4. its version, as every release changes it
new["System/version"] = ("version=%s\nchannel=alpha\n" % VERSION_B).encode()
# 3. a new file
new["System/update-test.txt"] = b"hello from release B\n"
removed = "bin/net-smoke"

lines = ["zandex-manifest 1", "version " + VERSION_B, "channel alpha"]
expect = []
for path in sorted(set(files) | set(new)):
    if path == removed:
        continue
    if path in new:
        data = new[path]
        h = sha(data)
        mode = files[path][2] if path in files else "644"
        lines.append("f %s %d %s %s" % (h, len(data), mode, path))
        with open(os.path.join(good, "objects", h), "wb") as f:
            f.write(gzip.compress(data, 9, mtime=0))
        expect.append("%s %s" % (path, h))
    else:
        h, size, mode = files[path]
        lines.append("f %s %d %s %s" % (h, size, mode, path))
# objects/AB/SHA as the server keeps them
for name in os.listdir(os.path.join(good, "objects")):
    os.makedirs(os.path.join(good, "objects", name[:2]), exist_ok=True)
    os.rename(os.path.join(good, "objects", name), os.path.join(good, "objects", name[:2], name))
# the patch for kernel.map (from A's copy, which the guest has)
a_map, b_map = os.path.join(work, "a.map"), os.path.join(work, "b.map")
open(a_map, "wb").write(old_map)
open(b_map, "wb").write(new["bin/kernel.map"])
frm, to = sha(old_map), sha(new["bin/kernel.map"])
patch = os.path.join(good, "patches", "%s-%s.zst" % (frm, to))
subprocess.run([zstd, "-q", "-19", "--long=27", "--patch-from=" + a_map, b_map, "-o", patch], check=True)
lines.append("p %s %s %d" % (frm, to, os.path.getsize(patch)))
manifest = ("\n".join(lines) + "\n").encode()
open(os.path.join(good, VERSION_B, "manifest"), "wb").write(manifest)


def feed(serial, notes):
    return json.dumps({"serial": serial, "releases": [
        {"version": VERSION_B, "channel": "alpha", "published": "2026-12-12T12:00:00Z", "notes": notes,
         "manifest": {"sha256": sha(manifest), "size": len(manifest)}}]}, indent=2) + "\n"


open(os.path.join(good, "updates.json"), "w").write(feed(SERIAL, "Test release B"))
sign(os.path.join(good, "updates.json"))

bad = os.path.join(out, "badsig")
shutil.copytree(good, bad)
open(os.path.join(bad, "updates.json"), "w").write(feed(SERIAL, "Test release B, changed"))

old = os.path.join(out, "old")
shutil.copytree(good, old)
open(os.path.join(old, "updates.json"), "w").write(feed(SERIAL - 100, "Test release B"))
sign(os.path.join(old, "updates.json"))

with open(os.path.join(out, "expect"), "w") as f:
    f.write("\n".join(expect) + "\n")
# what Go back must bring back (release A's copies)
with open(os.path.join(out, "expect-old"), "w") as f:
    for path in ("bin/kernel.map", "System/Themes/Aster.json", "System/version", removed):
        f.write("%s %s\n" % (path, files[path][0]))
with open(os.path.join(out, "patchname"), "w") as f:
    f.write(os.path.basename(patch) + "\n")
shutil.rmtree(work)
print("release %s: %d files, %d changed or new, patch %d bytes" % (VERSION_B, len(lines) - 4, len(expect), os.path.getsize(patch)))
