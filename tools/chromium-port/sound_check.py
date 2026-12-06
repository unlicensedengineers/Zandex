#!/usr/bin/env python3
"""Checks the WAV QEMU recorded while Chromium played pages/sound.html
(run-sound.sh): the sounds, cut at silences of 150 ms or more, must be a
440 Hz tone of about 2 s, an 880 Hz tone of about 3 s (the video's AAC) and a
660 Hz tone of about 2 s (the MP3), in that order. Prints
"[crsound] NAME: ok|FAIL (...)" lines and a SCORE; exit 0 only if all pass.

    sound_check.py CAPTURE.wav
"""
import struct
import sys
import wave


def segments(left, rate):
    """(start, end) frame ranges of sound between silences of >= 150 ms."""
    quiet = int(rate * 0.15)
    out, start, last_loud = [], None, None
    for i, v in enumerate(left):
        if abs(v) > 300:
            if start is None:
                start = i
            last_loud = i
        elif start is not None and i - last_loud > quiet:
            out.append((start, last_loud + 1))
            start = None
    if start is not None:
        out.append((start, last_loud + 1))
    return [s for s in out if s[1] - s[0] > rate // 10]


def frequency(samples, rate):
    """From zero crossings over the middle of the segment."""
    n = len(samples)
    mid = samples[n // 4: 3 * n // 4]
    crossings = sum(1 for a, b in zip(mid, mid[1:]) if (a < 0) != (b < 0))
    return crossings * rate / (2 * len(mid)) if mid else 0


def main():
    w = wave.open(sys.argv[1])
    rate, channels, width = w.getframerate(), w.getnchannels(), w.getsampwidth()
    raw = w.readframes(w.getnframes())
    if not raw:
        # QEMU writes the sizes into the header only when it exits cleanly.
        raw = open(sys.argv[1], "rb").read()[44:]
        raw = raw[:len(raw) - len(raw) % (2 * channels)]
    if width != 2:
        print("[crsound] format: FAIL (%d-byte samples)" % width)
        return 1
    data = struct.unpack("<%dh" % (len(raw) // 2), raw)
    left = data[0::channels]
    right = data[1::channels] if channels > 1 else left
    segs = segments(left, rate)
    print("[crsound] %d s recorded at %d Hz, %d sounds: %s" % (
        len(left) // rate, rate, len(segs),
        ", ".join("%.2f s %.0f Hz" % ((e - s) / rate, frequency(left[s:e], rate)) for s, e in segs)))
    want = [("web audio 440 Hz", 440, 2.0), ("video's AAC 880 Hz", 880, 3.0), ("MP3 660 Hz", 660, 2.0)]
    passed = failed = 0
    found = [(s, e) for s, e in segs if (e - s) / rate > 0.5]
    for i, (name, hz, seconds) in enumerate(want):
        if i >= len(found):
            print("[crsound] %s: FAIL (missing)" % name)
            failed += 1
            continue
        s, e = found[i]
        f, d = frequency(left[s:e], rate), (e - s) / rate
        fr = frequency(right[s:e], rate)
        ok = abs(f - hz) < hz * 0.02 and abs(fr - hz) < hz * 0.02 and abs(d - seconds) < 0.35
        print("[crsound] %s: %s (%.1f Hz left, %.1f Hz right, %.2f s)" % (name, "ok" if ok else "FAIL", f, fr, d))
        passed, failed = passed + ok, failed + (not ok)
    # Clicks: a jump of more than a quarter of full scale inside a tone.
    clicks = 0
    for s, e in found:
        seg = left[s + 100:e - 100]
        clicks += sum(1 for a, b in zip(seg, seg[1:]) if abs(a - b) > 8192)
    ok = clicks == 0
    print("[crsound] no clicks or gaps inside the tones: %s (%d)" % ("ok" if ok else "FAIL", clicks))
    passed, failed = passed + ok, failed + (not ok)
    print("[crsound] SCORE pass=%d fail=%d" % (passed, failed))
    return 0 if failed == 0 else 1


sys.exit(main())
