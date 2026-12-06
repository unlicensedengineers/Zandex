#!/usr/bin/env python3
"""Screen sharing in Chromium (run-share.sh: chrome on /cr/share.html with
--auto-select-desktop-capture-source="Entire screen"): a click on the page's
button calls getDisplayMedia; InstantOS asks once ("Allow Chromium to see your
screen?"), Enter allows it; the page then receives frames of the screen, its
own magenta square among them; Stop in the taskbar's sharing popup ends the
track (the page sees "ended"). [crshare] SCORE ... fail=0."""
import os
import re
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "netsurf-suite"))
import drive  # noqa: E402

OUT = os.environ["OUT_DIR"]
TITLE_BAR = 40
TASKBAR_H, TASKBAR_MARGIN = 52, 12
DANGER_SOFT = (0xfc, 0xe4, 0xe9)   # status/danger-bg: the sharing button
ACCENT = (0x62, 0x49, 0xd8)        # accent/primary: the question's Allow


class Args:
    out = OUT
    serial = os.path.join(OUT, "serial.log")
    qmp = os.path.join(OUT, "qmp.sock")


class Check(drive.Drive):
    def __init__(self):
        super().__init__(Args)

    def check(self, ok, what, detail=""):
        detail = ("%s, " % detail if detail else "") + "t=%.0fs" % (time.time() - self.start)
        self.total += 1
        self.passed += bool(ok)
        print("[crshare] %s %s (%s)" % ("PASS" if ok else "FAIL", what, detail), flush=True)
        return ok

    def shot(self, tag):
        self.shot_no += 1
        return self.qmp.screendump(os.path.join(OUT, "cr-%d-%s.ppm" % (self.shot_no, tag)))

    def window(self):
        m = re.search(r"\[graphics\.compositor\] window id=\d+ x=(-?\d+) y=(-?\d+) w=(\d+) h=(\d+) title=share",
                      self.serial())
        return tuple(int(v) for v in m.groups()) if m else None

    def says(self, pattern, since=0):
        found = re.findall(r'"share: ' + pattern, self.serial()[since:])
        return found[-1] if found else None

    def run(self):
        self.qmp = drive.Qmp(Args.qmp)
        if not self.wait(lambda: "[crtest] shell started" in self.serial(), 240, 2):
            self.check(False, "chrome started")
            return
        win = self.wait(self.window, 180, 2)
        if not self.check(win is not None, "its window is on the desktop", str(win)):
            return
        x, y, w, h = win
        time.sleep(15)   # the page drawn
        first = self.shot("page")
        sw, sh = first.width, first.height

        # The page's origin from its magenta square (at 400,20 in the page; Chrome's
        # tab strip and toolbar sit above it), then the button at its top left:
        # a click is the user activation getDisplayMedia needs.
        count, box = first.find((255, 0, 255))
        if not self.check(count > 10000, "the page is drawn", "%d magenta pixels" % count):
            return
        self.click(box[0] - 400 + 180, box[1] - 20 + 60)
        asked = self.wait(lambda: re.search(r"\[capture\] (\S+) \(pid \d+, (\S+)\) asks to see the screen",
                                            self.serial()), 60, 1)
        self.check(asked is not None, "Chromium asks InstantOS for the screen",
                   asked.group(0) if asked else (self.says(r"([^\"]*)") or "the page said nothing"))
        if not asked:
            return
        question = self.wait(lambda: (lambda img: img if img.find(ACCENT)[0] > 400 else None)(self.shot("question")),
                             20, 1)
        self.check(question is not None, "InstantOS shows its question")
        self.qmp.keys("ret")
        started = self.wait(lambda: self.says(r"started ([^\"]*)"), 60, 1)
        self.check(started is not None, "getDisplayMedia gives the page the screen", str(started))

        def frames():
            m = self.says(r"frames (\d+) size (\d+)x(\d+) magenta (\d+)")
            return tuple(int(v) for v in m) if m else None
        seen = self.wait(lambda: (lambda f: f if f and f[0] > 10 and f[3] > 50 else None)(frames()), 60, 2)
        f = frames()
        self.check(seen is not None, "frames arrive, the page's own magenta square in them",
                   "frames/size/magenta %s" % (f,))
        if f:
            self.check((f[1], f[2]) == (sw, sh), "at the screen's size", "%dx%d, screen %dx%d" % (f[1], f[2], sw, sh))
        before = f[0] if f else 0
        time.sleep(5)
        after = frames()
        self.check(after is not None and after[0] > before + 20, "they keep coming",
                   "%s -> %s in 5 s" % (before, after[0] if after else None))
        self.check(re.search(r"\[capture\] \S+: allowed", self.serial()) is not None, "InstantOS logged the answer")

        # Stop from the taskbar's sharing button.
        sharing = self.shot("sharing")
        bar = (sw // 2, sh - TASKBAR_MARGIN - TASKBAR_H, sw - TASKBAR_MARGIN, sh - TASKBAR_MARGIN)
        count, found = sharing.find(DANGER_SOFT, bar)
        if not self.check(count > 400, "the taskbar shows the sharing button", "%d pixels" % count):
            return
        self.click((found[0] + found[2]) // 2, (found[1] + found[3]) // 2)
        time.sleep(1.5)
        popup_h = 52 + 52 + 12
        card_x = found[2] - 320
        card_y = (sh - TASKBAR_MARGIN - TASKBAR_H) - 8 - popup_h
        self.click(card_x + 320 - 16 - 36, card_y + 52 + 26)
        self.check(self.wait(lambda: "[capture] stopped from the taskbar" in self.serial(), 10, 1),
                   "Stop ends the session")
        ended = self.wait(lambda: self.says(r"(ended)"), 30, 1)
        self.check(ended is not None, "the page's track ends")
        self.check("[crtest] shell ended" not in self.serial(), "the browser kept running")

    def score(self):
        print("[crshare] SCORE pass=%d total=%d fail=%d" % (self.passed, self.total, self.total - self.passed),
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
