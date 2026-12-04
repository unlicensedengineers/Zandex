#!/usr/bin/env python3
"""Every change the InstantOS port makes to Node.js's source: patch-node.py NODE_DIR.

Each edit must match exactly once (or already be applied); a file is written
only when it changes, so ninja does not rebuild what did not."""
import sys
from pathlib import Path

root = Path(sys.argv[1])
failed = False


def edit(path, old, new):
    global failed
    f = root / path
    text = f.read_text()
    if new in text:
        return
    if text.count(old) != 1:
        print(f"patch-node: {path}: expected one match, found {text.count(old)}: {old[:60]!r}", file=sys.stderr)
        failed = True
        return
    f.write_text(text.replace(old, new))
    print(f"patch-node: {path}")


EDITS = [
    # c-ares: mlibc has no getservbyport_r (its own lookup is used instead).
    ("deps/cares/config/linux/ares_config.h", "#define HAVE_GETSERVBYPORT_R 1", "/* #undef HAVE_GETSERVBYPORT_R */"),
]

for e in EDITS:
    edit(*e)
sys.exit(1 if failed else 0)
