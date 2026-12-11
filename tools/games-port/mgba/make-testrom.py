#!/usr/bin/env python3
"""Pads the test ROM to 32 KiB and writes its header checksum (0xBD)."""
import sys

data = bytearray(open(sys.argv[1], "rb").read())
data += bytes(max(0, 0x8000 - len(data)))
data[0xBD] = (-(sum(data[0xA0:0xBD]) + 0x19)) & 0xFF
open(sys.argv[2], "wb").write(data)
