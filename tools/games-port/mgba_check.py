#!/usr/bin/env python3
"""mGBA (SDL2) in QEMU (tools/run-game-check.sh GAME=mgba): it runs the
check's own ROM (tools/games-port/mgba/testrom.S), which fills the screen blue
and green while A is held. The window opens, its sound stream goes to
audio-manager, the screen turns blue, holding X (mGBA's A) turns it green and
letting go blue again.
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from freedoom_check import GameCheck, main_args  # noqa: E402


def share(s, test):
    """The share of sampled pixels passing `test(r, g, b)`."""
    n = hit = 0
    p = s.pixels
    for i in range(0, len(p) - 2, 3 * 11):
        n += 1
        if test(p[i], p[i + 1], p[i + 2]):
            hit += 1
    return hit / max(1, n)


def blue(r, g, b):
    return b > 200 and r < 40 and g < 40


def green(r, g, b):
    return g > 200 and r < 40 and b < 40


class MgbaCheck(GameCheck):
    name = "mgba-check"

    def body(self):
        if not self.opened():
            return
        self.check(bool(self.wait_serial(r"\[audio\] stream opened", 30)), "its sound goes to audio-manager")
        time.sleep(3)
        s = self.shot("blue")
        self.check(share(s, blue) > 0.02, "the ROM's blue screen is shown", "%.2f blue" % share(s, blue))
        self.qmp.key("x", True)
        time.sleep(1)
        g = self.shot("green")
        self.qmp.key("x", False)
        time.sleep(1)
        b = self.shot("blue-again")
        self.check(share(g, green) > 0.02 and share(g, blue) < 0.01, "holding X (A) turns it green",
                   "%.2f green" % share(g, green))
        self.check(share(b, blue) > 0.02, "letting go turns it blue again")
        log = self.serial()
        self.check("User process crash" not in log and "Unknown Instruction" not in log, "nothing crashed")


if __name__ == "__main__":
    sys.exit(MgbaCheck(main_args()).run())
