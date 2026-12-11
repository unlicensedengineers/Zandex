#!/usr/bin/env python3
"""Minecraft through portablemc on Zandex, checked in QEMU (tools/run-portablemc-check.sh).

Boots the desktop with a disk whose /autorun.sh runs `minecraft VERSION --demo`
(tools/portablemc-port/minecraft): portablemc downloads the version from
Mojang inside the OS (rustls, the system's CA bundle), then starts it with
Zandex's Java and LWJGL natives. The game's log lines that matter come through
the serial log as "PMCHECK mc: ...": LWJGL's version, OpenAL on our device,
the texture atlases built; then a screendump of the title screen.

  python3 pmc_check.py --iso ISO --disk DISK --out OUT_DIR --lwjgl 3.3.3
"""
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "sdl-port"))
from check import Check, main_args  # noqa: E402


class PmcCheck(Check):
    name = "pmc-check"
    memory = "6G"
    smp = "4"

    def body(self):
        lwjgl = os.environ.get("PMC_LWJGL", "")
        v = self.wait_serial(r"PMCHECK version portablemc (\S+)", 600)
        if not self.check(bool(v), "portablemc runs", v.group(0) if v else "no version line"):
            print(self.serial()[-3000:])
            return
        t0 = time.time()
        b = self.wait_serial(r"PMCHECK mc: [^\n]*Backend library: LWJGL version (\S+)|PMCHECK exit[^\n]*", 3000)
        if not self.check(bool(b) and b.group(1) is not None, "the version installs and the game starts",
                          "%s after %d s" % (b.group(0).strip() if b else "nothing", time.time() - t0)):
            print(self.serial()[-4000:])
            return
        self.check(not lwjgl or b.group(1).startswith(lwjgl), "with LWJGL " + (lwjgl or "?"), b.group(1))
        s = self.wait_serial(r"PMCHECK mc: [^\n]*Sound engine started|PMCHECK exit[^\n]*", 900)
        al = re.search(r"OpenAL initialized on device ([^\n]*)", self.serial())
        self.check(bool(s) and "Sound engine" in s.group(0), "the sound engine starts (OpenAL)",
                   al.group(1).strip() if al else (s.group(0).strip() if s else "no line"))
        a = self.wait_serial(r"PMCHECK mc: [^\n]*Created: (\d+x\d+x\d+) minecraft:textures/atlas/blocks"
                             r"|PMCHECK exit[^\n]*", 900)
        self.check(bool(a) and a.group(1) is not None, "the resources load (block atlas)",
                   a.group(0).strip() if a else "no line")
        # softpipe draws a frame in seconds: give the title screen time.
        time.sleep(int(os.environ.get("PMC_SETTLE", "60")))
        shot = self.shot("title")
        # The title screen (1.21's panorama, 26.x's plain backdrop) is dark and
        # covers the middle of the screen; the light desktop there is not.
        w, h, px = shot.width, shot.height, shot.pixels
        box = [px[(y * w + x) * 3:(y * w + x) * 3 + 3]
               for y in range(h * 3 // 10, h * 7 // 10, 3) for x in range(w // 4, w * 3 // 4, 3)]
        dark = sum(1 for p in box if p[0] * 3 + p[1] * 6 + p[2] < 1100) / len(box)
        colours = len(set(box))
        self.check(dark > 0.5 and colours > 60, "the title screen is drawn",
                   "%d%% dark, %d colours in the middle" % (dark * 100, colours))
        # F11: the game asks SDL for fullscreen, SDL the compositor; the
        # whole screen is then the game's: the strips where the desktop's
        # top and the taskbar were are the game's dark backdrop (its light
        # text is elsewhere), and a second F11 brings the window back.
        def dark_share(s, y0, y1):
            p, w = s.pixels, s.width
            pts = [p[(y * w + x) * 3:(y * w + x) * 3 + 3] for y in range(y0, y1, 3) for x in range(0, w, 3)]
            return sum(1 for c in pts if c[0] * 3 + c[1] * 6 + c[2] < 1100) / len(pts)

        def strips(s):
            return dark_share(s, 0, 40), dark_share(s, s.height - 60, s.height - 8)
        wtop, wbottom = strips(shot)
        self.qmp.cmd("send-key", keys=[{"type": "qcode", "data": "f11"}])
        time.sleep(int(os.environ.get("PMC_FULLSCREEN_SETTLE", "20")))
        ftop, fbottom = strips(self.shot("fullscreen"))
        self.check(ftop > 0.9 and fbottom > 0.6 and wbottom < 0.3, "F11 makes the game fullscreen",
                   "top/bottom strips %d%%/%d%% dark (windowed %d%%/%d%%)"
                   % (ftop * 100, fbottom * 100, wtop * 100, wbottom * 100))
        self.qmp.cmd("send-key", keys=[{"type": "qcode", "data": "f11"}])
        time.sleep(int(os.environ.get("PMC_FULLSCREEN_SETTLE", "20")))
        btop, bbottom = strips(self.shot("windowed"))
        self.check(bbottom < 0.3, "a second F11 brings the window back",
                   "top/bottom strips %d%%/%d%% dark" % (btop * 100, bbottom * 100))
        log = self.serial()
        self.check("PMCHECK exit" not in log, "the game is still running", "")
        crashes = log.count("User process crash")
        self.check(crashes == 0, "no process crashed", "%d" % crashes)


if __name__ == "__main__":
    sys.exit(PmcCheck(main_args()).run())
