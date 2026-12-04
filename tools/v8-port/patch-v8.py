#!/usr/bin/env python3
"""Every change the InstantOS port makes to V8's source: patch-v8.py V8_DIR.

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
        print(f"patch-v8: {path}: expected one match, found {text.count(old)}: {old[:60]!r}", file=sys.stderr)
        failed = True
        return
    f.write_text(text.replace(old, new))
    print(f"patch-v8: {path}")


EDITS = [
]

for e in EDITS:
    edit(*e)
sys.exit(1 if failed else 0)
