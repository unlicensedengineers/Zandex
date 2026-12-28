#!/usr/bin/env python3
"""What differs between two browsers' facts (probe.py --facts): facts_diff.py A.json B.json"""
import json
import sys

a, b = (json.load(open(p, encoding="utf-8")) for p in sys.argv[1:3])
for k in sorted(set(a) | set(b)):
    x, y = a.get(k, "(absent)"), b.get(k, "(absent)")
    if x == y:
        continue
    if k.startswith("names."):
        print("%s\n   only A: %s\n   only B: %s" % (k, sorted(set(x) - set(y)), sorted(set(y) - set(x))))
    else:
        print("%s\n   A: %s\n   B: %s" % (k, x, y))
