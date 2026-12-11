#!/usr/bin/env python3
"""Freedoom (Chocolate Doom on SDL2) played in QEMU (tools/run-game-check.sh).

The disk's /autorun.sh starts /Apps/Freedoom/stuff/bin/freedoom once the
desktop is up. Over QMP: the game's window appears and plays its sound through
audio-manager, the title and demo animate, Escape opens the menu, Enter, Enter
starts a game, and walking forward changes the view. Screendumps go to --out.

  python3 freedoom_check.py --iso ISO --disk DISK --out OUT_DIR
"""
import os
import re
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "sdl-port"))
from check import Check, main_args  # noqa: E402


def differ(a, b):
    """How many pixels of two screendumps differ."""
    n = 0
    pa, pb = a.pixels, b.pixels
    for i in range(0, min(len(pa), len(pb)), 3 * 7):   # every 7th pixel is plenty
        if pa[i:i + 3] != pb[i:i + 3]:
            n += 1
    return n * 7


def colours(s):
    return len({s.pixels[i:i + 3] for i in range(0, len(s.pixels), 3 * 13)})


class GameCheck(Check):
    def opened(self):
        """The game's window is on screen (a fullscreen one logs no geometry)."""
        w = self.wait_serial(r"\[motion\] window id=\d+ opened in \d+ ms", 300)
        self.check(bool(w), "the game opens a window", w.group(0) if w else "no window")
        return w


class FreedoomCheck(GameCheck):
    name = "freedoom-check"

    def body(self):
        w = self.opened()
        if not w:
            return
        self.check(bool(self.wait_serial(r"\[audio\] stream opened", 30)), "its sound goes to audio-manager")
        time.sleep(10)          # title, then the demo
        a = self.shot("demo-a")
        time.sleep(2)
        b = self.shot("demo-b")
        self.check(colours(a) > 40, "the picture is the game's (many colours)", "%d colours" % colours(a))
        d = differ(a, b)
        self.check(d > 5000, "the demo plays (the screen moves)", "%d pixels changed" % d)

        self.qmp.keys("esc")
        time.sleep(1.5)
        m = self.shot("menu")
        self.qmp.keys("ret")      # New Game
        time.sleep(1)
        self.qmp.keys("ret")      # the skill
        time.sleep(3)
        g0 = self.shot("game-start")
        self.qmp.key("up", True)
        time.sleep(1.5)
        self.qmp.key("up", False)
        self.qmp.key("left", True)
        time.sleep(1)
        self.qmp.key("left", False)
        time.sleep(0.5)
        g1 = self.shot("game-walked")
        d = differ(g0, g1)
        self.check(d > 20000, "walking and turning change the view", "%d pixels changed" % d)
        self.check(differ(m, g0) > 20000, "the menu led into a game")
        log = self.serial()
        self.check("User process crash" not in log and "Unknown Instruction" not in log, "nothing crashed")
        under = re.findall(r"\[audio\] underrun (\d+)", log)
        print("[%s] note: %d underruns logged" % (self.name, len(under)), flush=True)


if __name__ == "__main__":
    sys.exit(FreedoomCheck(main_args()).run())
