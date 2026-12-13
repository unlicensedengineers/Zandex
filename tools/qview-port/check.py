#!/usr/bin/env python3
"""qView on Zandex (tools/run-qview-check.sh): the picture /autorun.sh opens
must be on screen in qView's window, its white square in the middle of the
pink, and nothing may crash.

  python3 check.py --iso ISO --disk DISK --out OUT_DIR
"""
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "sdl-port"))
from check import Check, main_args  # noqa: E402

PINK = (0xD0, 0x30, 0x7A)
WHITE = (0xFF, 0xFF, 0xFF)


class QViewCheck(Check):
    name = "qview-check"
    memory = "3G"
    smp = "2"

    def body(self):
        # The window's own log line can be cut by qView's console output, so
        # the screen is what counts: the picture within two minutes.
        box = shot = None
        deadline = time.time() + 240
        while time.time() < deadline and not box:
            time.sleep(10)
            shot = self.shot("qview")
            box = shot.box_of(PINK)
            if box and ((box[2] - box[0]) < 160 or (box[3] - box[1]) < 100):
                box = None
        aspect = (box[2] - box[0]) / max(1, box[3] - box[1]) if box else 0
        if not self.check(bool(box) and abs(aspect - 1.6) < 0.1, "qView draws the picture (pink, at its 320x200 aspect)",
                          "%s aspect %.2f" % (box, aspect)):
            print(self.serial()[-3000:])
            return
        cx, cy = (box[0] + box[2]) // 2, (box[1] + box[3]) // 2

        def at(x, y):
            i = (y * shot.width + x) * 3
            return tuple(shot.pixels[i:i + 3])
        centre, side = at(cx, cy), at(box[0] + (box[2] - box[0]) // 8, cy)
        self.check(centre == WHITE and side == PINK, "its white square is in the middle",
                   "centre %s, left %s" % (centre, side))
        welcome = "title=Welcome" in self.serial()
        self.check(not welcome, "no first-start dialog (settings read from ~/.config/qView)", "welcome" if welcome else "")
        m = self.wait_serial(r"QVIEW minute", 120)
        time.sleep(5)
        tail = self.serial()[-6000:]
        self.check(bool(m) and "libexec/qview" in tail, "qView still runs after a minute",
                   "listed" if "libexec/qview" in tail else "not in process.manager's list")
        crashes = self.serial().count("User process crash")
        self.check(crashes == 0, "no process crashed", "%d" % crashes)


if __name__ == "__main__":
    sys.exit(QViewCheck(main_args()).run())
