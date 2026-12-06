#!/usr/bin/env python3
"""Chromium's GPU work in a process of its own (run-desktop.sh's COMMAND; chrome
on /cr/webgl.html with ANGLE on SwiftShader and no --in-process-gpu): the
WebGL page is drawn by the GPU process through the kernel's WindowShare; then
that process crashes (DRIVER_CFLAGS='-DEXTRA_ENV="INSTANTOS_GPU_CRASH_AFTER_S=30"':
a null write 30 s after it starts drawing), and the browser must go on: a new
GPU process takes the window over and the page, reloaded, draws WebGL again.
[crgpu] SCORE ... fail=0."""
import os
import re
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "netsurf-suite"))
import drive  # noqa: E402

OUT = os.environ["OUT_DIR"]
TITLE_BAR = 40
ORANGE = (230, 77, 26)     # the triangle: vec4(0.9, 0.3, 0.1, 1)
BLUE = (26, 102, 204)      # the clear colour: (0.1, 0.4, 0.8)


class Args:
    out = OUT
    serial = os.path.join(OUT, "serial.log")
    qmp = os.path.join(OUT, "qmp.sock")


def near(image, rgb, box, slack=12):
    """Pixels within `slack` of `rgb` in each channel inside `box`."""
    x0, y0, x1, y1 = box
    x0, y0 = max(0, x0), max(0, y0)
    x1, y1 = min(image.width, x1), min(image.height, y1)
    count = 0
    r, g, b = rgb
    for yy in range(y0, y1, 2):
        row = image.pixels[(yy * image.width + x0) * 3:(yy * image.width + x1) * 3]
        for i in range(0, len(row) - 2, 6):
            if abs(row[i] - r) <= slack and abs(row[i + 1] - g) <= slack and abs(row[i + 2] - b) <= slack:
                count += 1
    return count * 4   # every other row and column


class Check(drive.Drive):
    def __init__(self):
        super().__init__(Args)

    def check(self, ok, what, detail=""):
        detail = ("%s, " % detail if detail else "") + "t=%.0fs" % (time.time() - self.start)
        self.total += 1
        self.passed += bool(ok)
        print("[crgpu] %s %s (%s)" % ("PASS" if ok else "FAIL", what, detail), flush=True)
        return ok

    def shot(self, tag):
        self.shot_no += 1
        return self.qmp.screendump(os.path.join(OUT, "cr-%d-%s.ppm" % (self.shot_no, tag)))

    def window(self):
        m = re.search(r"\[graphics\.compositor\] window id=\d+ x=(-?\d+) y=(-?\d+) w=(\d+) h=(\d+) title=webgl",
                      self.serial())
        return tuple(int(v) for v in m.groups()) if m else None

    def drawers(self):
        return re.findall(r"\[(\d+):\d+:[^\]]*\] instantos: pid \d+ draws into window", self.serial())

    def webgl_drawn(self, win):
        x, y, w, h = win
        box = (x, y + TITLE_BAR, x + w, y + h)
        image = self.qmp.screendump(os.path.join(OUT, "probe.ppm"))
        orange = near(image, ORANGE, box)
        blue = near(image, BLUE, box)
        return (orange, blue) if orange > 2000 and blue > 10000 else None

    def run(self):
        self.qmp = drive.Qmp(Args.qmp)
        if not self.wait(lambda: "[crtest] shell started" in self.serial(), 240, 2):
            self.check(False, "chrome started")
            return
        win = self.wait(self.window, 180, 2)
        if not self.check(win is not None, "its window is on the desktop", str(win)):
            return
        x, y, w, h = win

        first = self.wait(lambda: self.webgl_drawn(win), 120, 3)
        self.shot("first")
        self.check(first is not None, "WebGL is drawn in the window", "orange/blue %s" % (first,))
        drawers = self.drawers()
        self.check(len(drawers) >= 1, "another process (the GPU process) draws into the window",
                   "drawing pids %s" % sorted(set(drawers)))
        gpu_pid = drawers[0] if drawers else None

        # It crashes (INSTANTOS_GPU_CRASH_AFTER_S in the driver's environment).
        crashed = self.wait(lambda: re.search(r"GPU process exited unexpectedly: exit_code=\d+", self.serial()), 120, 2)
        self.check(crashed is not None, "the GPU process crashes and the browser notices",
                   crashed.group(0) if crashed else "no sign of it")

        # A new GPU process takes the window over.
        new = self.wait(lambda: [p for p in self.drawers() if p != gpu_pid], 120, 2)
        self.check(bool(new), "a new GPU process draws into the window", "pids %s" % sorted(set(new or [])))

        # The page, reloaded, draws WebGL again; the browser never went away.
        self.qmp.keys("f5")
        again = self.wait(lambda: self.webgl_drawn(win), 120, 3)
        self.shot("after")
        self.check(again is not None, "after a reload WebGL is drawn again", "orange/blue %s" % (again,))
        # The window keeps its last frame whatever happens: the page's own frame
        # count (logged every 5 s) must move again after the reload.
        mark = len(self.serial())

        def counts():
            return [int(n) for n in re.findall(r'"webgl frames (\d+)"', self.serial()[mark:])]
        moving = self.wait(lambda: (lambda c: c if len(c) >= 2 and c[-1] > c[-2] else None)(counts()), 60, 2)
        self.check(moving is not None, "the page draws new frames after the reload", "frame counts %s" % (counts()[-4:],))
        # The driver's child is the browser: it prints "shell ended" when it goes.
        self.check("[crtest] shell ended" not in self.serial(), "the browser kept running")

    def score(self):
        print("[crgpu] SCORE pass=%d total=%d fail=%d" % (self.passed, self.total, self.total - self.passed),
              flush=True)
        return self.total > 0 and self.passed == self.total


def main():
    c = Check()
    try:
        c.run()
    finally:
        ok = c.score()
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
