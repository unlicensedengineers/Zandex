#!/usr/bin/env python3
"""chrome with --use-gl=egl (the launcher's default on the PC) where there is
no GPU (QEMU), its GPU work in a process of its own (run-desktop.sh's COMMAND,
on /cr/webgl.html): the browser must see there is no GPU node, draw on the
CPU and show the page; nothing crashes. [crgpu] SCORE ... fail=0."""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from gpu_crash_check import Check, near, TITLE_BAR  # noqa: E402

GREEN = (46, 125, 50)    # the page's 2D canvas (#2e7d32)


class FallbackCheck(Check):
    def run(self):
        import drive
        from gpu_crash_check import Args
        self.qmp = drive.Qmp(Args.qmp)
        if not self.wait(lambda: "[crtest] shell started" in self.serial(), 240, 2):
            self.check(False, "chrome started")
            return
        said = self.wait(lambda: re.search(r"instantos: --use-gl=egl unavailable \([^)]*\)", self.serial()), 180, 2)
        self.check(said is not None, "the browser sees there is no GPU and draws on the CPU",
                   said.group(0) if said else "no such line")
        win = self.wait(self.window, 180, 2)
        self.check(win is not None, "its window is on the desktop", str(win))
        if not win:
            return
        x, y, w, h = win
        box = (x, y + TITLE_BAR, x + w, y + h)
        drawn = self.wait(lambda: (lambda n: n if n > 10000 else None)(
            near(self.qmp.screendump(os.path.join(os.environ["OUT_DIR"], "probe.ppm")), GREEN, box)), 180, 3)
        self.shot("page")
        self.check(drawn is not None, "the page is drawn (its 2D canvas)", "green %s" % (drawn,))
        serial = self.serial()
        self.check("User process crash" not in serial and "GPU process exited unexpectedly" not in serial
                   and "[crtest] shell ended" not in serial, "nothing crashed")


def main():
    c = FallbackCheck()
    try:
        c.run()
    finally:
        ok = c.score()
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
