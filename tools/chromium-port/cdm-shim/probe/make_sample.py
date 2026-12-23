#!/usr/bin/env python3
"""Encrypted video samples for cdm-probe --sample (standard library only).

Reads the start of a CENC-encrypted single-file fMP4 (default: Shaka's
"angel-one" Widevine stream at 144p), takes the default key id and IV size
from its tenc box and the first fragment's samples (trun sizes, senc IVs and
subsamples, the mdat bytes), and writes them as

    "CDMS" u32 count, then per sample: 16-byte key id, 16-byte IV (zero
    padded), u32 subsample count, (u32 clear, u32 cipher) each, u32 size, bytes

all little-endian. The probe decrypts each and checks the result is H.264 in
length-prefixed NAL units.

    make_sample.py OUT [URL] [COUNT]
"""
import struct
import sys
import urllib.request

URL = "https://storage.googleapis.com/shaka-demo-assets/angel-one-widevine/v-0144p-0100k-libx264.mp4"


def boxes(data, start, end):
    at = start
    while at + 8 <= end:
        size, kind = struct.unpack(">I4s", data[at:at + 8])
        header = 8
        if size == 1:
            size = struct.unpack(">Q", data[at + 8:at + 16])[0]
            header = 16
        if size == 0:
            size = end - at
        if size < header or at + size > end:
            break
        yield kind.decode("latin-1"), at, at + header, at + size
        at += size


def find(data, start, end, path):
    """The first box along path ("moov/trak/..."), as (start, body, end)."""
    first, _, rest = path.partition("/")
    for kind, s, body, e in boxes(data, start, end):
        if kind != first:
            continue
        if not rest:
            return s, body, e
        inner = body
        if kind == "stsd":
            inner = body + 8           # version, flags, entry count
        elif kind == "encv":
            inner = body + 78          # a visual sample entry's fields
        elif kind == "enca":
            inner = body + 28
        found = find(data, inner, e, rest)
        if found:
            return found
    return None


def main():
    out = sys.argv[1]
    url = sys.argv[2] if len(sys.argv) > 2 else URL
    count = int(sys.argv[3]) if len(sys.argv) > 3 else 8
    req = urllib.request.Request(url, headers={"Range": "bytes=0-1500000"})
    data = urllib.request.urlopen(req, timeout=60).read()

    tenc = find(data, 0, len(data), "moov/trak/mdia/minf/stbl/stsd/encv/sinf/schi/tenc")
    if not tenc:
        sys.exit("no tenc box (not CENC video?)")
    _, body, _ = tenc
    # version/flags 4, reserved 1, pattern 1, isProtected 1, IV size 1, KID 16
    iv_size = data[body + 7]
    kid = data[body + 8:body + 24]

    # The first fragment with an senc box (streams often start in the clear).
    moof = traf = trun = senc = tfhd = None
    for kind, s, b, e in boxes(data, 0, len(data)):
        if kind != "moof":
            continue
        t = find(data, b, e, "traf")
        if t and find(data, t[1], t[2], "senc"):
            moof, traf = (s, b, e), t
            break
    if not moof:
        sys.exit("no encrypted fragment in the first 1.5 MB")
    ms, mb, me = moof
    _, tb, te = traf
    trun = find(data, tb, te, "trun")
    senc = find(data, tb, te, "senc")
    tfhd = find(data, tb, te, "tfhd")

    # tfhd: a default sample size.
    _, hb, _ = tfhd
    tf_flags = struct.unpack(">I", data[hb:hb + 4])[0] & 0xFFFFFF
    p = hb + 8
    if tf_flags & 0x1: p += 8
    if tf_flags & 0x2: p += 4
    if tf_flags & 0x8: p += 4
    default_size = struct.unpack(">I", data[p:p + 4])[0] if tf_flags & 0x10 else 0

    _, rb, _ = trun
    flags = struct.unpack(">I", data[rb:rb + 4])[0] & 0xFFFFFF
    n = struct.unpack(">I", data[rb + 4:rb + 8])[0]
    p = rb + 8
    data_offset = 0
    if flags & 0x1:
        data_offset = struct.unpack(">i", data[p:p + 4])[0]
        p += 4
    if flags & 0x4: p += 4
    sizes = []
    for _ in range(n):
        if flags & 0x100: p += 4
        size = default_size
        if flags & 0x200:
            size = struct.unpack(">I", data[p:p + 4])[0]
            p += 4
        if flags & 0x400: p += 4
        if flags & 0x800: p += 4
        sizes.append(size)

    _, sb, _ = senc
    sflags = struct.unpack(">I", data[sb:sb + 4])[0] & 0xFFFFFF
    sn = struct.unpack(">I", data[sb + 4:sb + 8])[0]
    p = sb + 8
    entries = []
    for _ in range(sn):
        iv = data[p:p + iv_size]
        p += iv_size
        subs = []
        if sflags & 0x2:
            k = struct.unpack(">H", data[p:p + 2])[0]
            p += 2
            for _ in range(k):
                clear, cipher = struct.unpack(">HI", data[p:p + 6])
                p += 6
                subs.append((clear, cipher))
        entries.append((iv, subs))

    at = ms + data_offset
    samples = []
    for i in range(min(count, n, sn)):
        samples.append((entries[i][0], entries[i][1], data[at:at + sizes[i]]))
        at += sizes[i]

    with open(out, "wb") as f:
        f.write(b"CDMS" + struct.pack("<I", len(samples)))
        for iv, subs, payload in samples:
            f.write(kid + iv.ljust(16, b"\0"))
            f.write(struct.pack("<I", len(subs)))
            for clear, cipher in subs:
                f.write(struct.pack("<II", clear, cipher))
            f.write(struct.pack("<I", len(payload)) + payload)
    print("wrote %d samples (key %s, %d-byte IVs) to %s" % (len(samples), kid.hex(), iv_size, out))


if __name__ == "__main__":
    main()
