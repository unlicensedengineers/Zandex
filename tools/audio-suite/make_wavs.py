#!/usr/bin/env python3
"""Writes the WAV files the audio suite plays through audio-manager (step 5).

    make_wavs.py OUT_DIR

Each signal has 100 ms of zeros on both sides, like audio-test's, so the
capture splits at the silences. analyze.py checks what comes out:

    mgr-counter.wav  48 kHz s16 stereo: the frame counter for 3 s (bit-exact
                     through the mixer at unity gain and 0 dB master)
    mgr-tone44.wav   44.1 kHz s16 stereo: 997 Hz at 0.5 for 1 s (resampled)
    mgr-left.wav     48 kHz s16 stereo: 440 Hz at 0.5 on the left for 1 s
    mgr-right.wav    44.1 kHz float stereo: 880 Hz at 0.5 on the right for 1 s
                     (played at the same time as mgr-left: the mix)
    mgr-tone48.wav   48 kHz s16 stereo: 997 Hz at 0.5 for 1 s (stream volume,
                     master volume)
"""
import math
import os
import struct
import sys


def write_wav(path, rate, frames, float32=False):
    """frames: list of (left, right) samples, ints (s16) or floats."""
    channels = 2
    bits = 32 if float32 else 16
    if float32:
        data = b"".join(struct.pack("<ff", l, r) for l, r in frames)
    else:
        data = b"".join(struct.pack("<hh", l, r) for l, r in frames)
    block = channels * bits // 8
    fmt = struct.pack("<HHIIHH", 3 if float32 else 1, channels, rate, rate * block, block, bits)
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", 4 + 8 + len(fmt) + 8 + len(data)) + b"WAVE")
        f.write(b"fmt " + struct.pack("<I", len(fmt)) + fmt)
        f.write(b"data" + struct.pack("<I", len(data)) + data)


def padded(rate, body, zero):
    pad = [(zero, zero)] * (rate // 10)
    return pad + body + pad


def sine(rate, hz, seconds, amp, left=True, right=True, float32=False):
    out = []
    for i in range(round(seconds * rate)):
        v = amp * math.sin(2.0 * math.pi * hz * i / rate)
        s = v if float32 else int(round(v * 32767.0))
        z = 0.0 if float32 else 0
        out.append((s if left else z, s if right else z))
    return out


def counter(rate, seconds):
    out = []
    for n in range(round(seconds * rate)):
        m = n + 4096
        out.append((m & 0x7FFF, (m >> 15) & 0x7FFF))
    return out


def main(argv):
    if len(argv) != 2:
        print("usage: make_wavs.py OUT_DIR", file=sys.stderr)
        return 2
    out = argv[1]
    os.makedirs(out, exist_ok=True)
    write_wav(os.path.join(out, "mgr-counter.wav"), 48000, padded(48000, counter(48000, 3), 0))
    write_wav(os.path.join(out, "mgr-tone44.wav"), 44100, padded(44100, sine(44100, 997, 1, 0.5), 0))
    write_wav(os.path.join(out, "mgr-left.wav"), 48000, padded(48000, sine(48000, 440, 1, 0.5, right=False), 0))
    write_wav(os.path.join(out, "mgr-right.wav"), 44100,
              padded(44100, sine(44100, 880, 1, 0.5, left=False, float32=True), 0.0), float32=True)
    write_wav(os.path.join(out, "mgr-tone48.wav"), 48000, padded(48000, sine(48000, 997, 1, 0.5), 0))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
