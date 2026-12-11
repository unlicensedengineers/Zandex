#!/usr/bin/env python3
"""OpenAL Soft's Zandex backend through LWJGL, checked in QEMU (tools/run-openal-check.sh).

Boots the desktop with an HDA codec whose output QEMU records to a WAV and a
disk whose /autorun.sh starts AlCheck.java (tools/lwjgl-port/java): three
tones as OpenAL 3D sources. Checks the device (ALCHECK lines in the serial
log), then the recording: three tones of the right pitch and length, the
front one alike on both sides, the left one louder on the left, the right one
on the right.

  python3 openal_check.py --iso ISO --disk DISK --out OUT_DIR
"""
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "sdl-port"))
sys.path.insert(0, os.path.join(HERE, "..", "audio-suite"))
from check import Check, main_args  # noqa: E402
import analyze  # noqa: E402


class OpenAlCheck(Check):
    name = "openal-check"

    def __init__(self, args):
        super().__init__(args)
        self.wav = os.path.join(args.out, "out.wav")
        if os.path.exists(self.wav):
            os.remove(self.wav)
        self.audiodev = "wav,id=snd0,path=%s,out.frequency=48000" % self.wav

    def body(self):
        m = self.wait_serial(r"ALCHECK device=([^\n]*) renderer=([^\n]*) version=([^\n]*) rate=(\d+)", 600)
        devices = re.search(r"ALCHECK devices ([^\n]*)", self.serial())
        self.check(bool(devices) and "Zandex Audio" in devices.group(1), "OpenAL lists the Zandex Audio device",
                   devices.group(0).strip() if devices else "no devices line")
        # The default device's name is OpenAL Soft's own ("OpenAL Soft").
        if not self.check(bool(m) and m.group(4) == "48000", "the default device opens (48 kHz)",
                          m.group(0).strip() if m else "no device line"):
            print(self.serial()[-3000:])
            return
        self.check("OpenAL Soft" in m.group(2), "the renderer is OpenAL Soft", m.group(2).strip())
        bye = self.wait_serial(r"ALCHECK bye", 120)
        played = re.findall(r"ALCHECK played (\w+) (\d+) Hz in (\d+) ms, error=(-?\d+)", self.serial())
        self.check(len(played) == 3 and all(p[3] == "0" for p in played), "three sources play to their end, no AL error",
                   "; ".join(" ".join(p) for p in played))
        self.check(all(1400 <= int(p[2]) <= 2300 for p in played), "each 1.5 s source takes about 1.5 s",
                   ", ".join(p[2] for p in played))
        e = self.wait_serial(r"ALCHECK exit (\d+)", 30)
        self.check(bool(bye) and bool(e) and e.group(1) == "0", "the device closes and java exits 0",
                   e.group(0) if e else "")
        crashes = self.serial().count("User process crash")
        self.check(crashes == 0, "no process crashed", "%d" % crashes)

        # QEMU writes the WAV's sizes when it quits.
        try:
            self.qmp.cmd("quit")
        except Exception:
            pass
        try:
            self.proc.wait(timeout=20)
        except Exception:
            pass
        channels, rate, bits, _, samples = analyze.read_wav(self.wav)
        left, right = samples[0::2], samples[1::2]
        segs = [s for s in analyze.segments_of(left, right) if s[1] - s[0] > rate // 4]
        self.check(channels == 2 and rate == 48000 and bits == 16 and len(segs) == 3,
                   "the recording holds three tones", "%d segments: %s" % (len(segs), segs))
        if len(segs) != 3:
            return
        want = [("front", 440), ("left", 880), ("right", 660)]
        for (name, hz), (a, b) in zip(want, segs):
            secs = (b - a) / rate
            l = analyze.middle(left[a:b], 0.6)
            r = analyze.middle(right[a:b], 0.6)
            f = analyze.frequency(l if analyze.dbfs(l) > analyze.dbfs(r) else r)
            ld, rd = analyze.dbfs(l), analyze.dbfs(r)
            self.check(abs(f - hz) <= hz * 0.01 and 1.4 <= secs <= 1.6,
                       "%s: %d Hz for 1.5 s" % (name, hz), "%.1f Hz, %.2f s" % (f, secs))
            if name == "front":
                ok, how = abs(ld - rd) <= 1.0, "alike"
            elif name == "left":
                ok, how = ld - rd >= 6.0, "louder on the left"
            else:
                ok, how = rd - ld >= 6.0, "louder on the right"
            self.check(ok, "%s: %s" % (name, how), "L %.1f dBFS, R %.1f dBFS" % (ld, rd))


if __name__ == "__main__":
    sys.exit(OpenAlCheck(main_args()).run())
