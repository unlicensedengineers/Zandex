#!/usr/bin/env python3
"""content_shell on the desktop (run-desktop.sh's COMMAND), worked over QMP as
a user would: the first page is drawn in its window, a URL typed into the
address field loads (URL, default Wikipedia), the wheel scrolls the page, a
click on the page lands. Screendumps go to $OUT_DIR (cr-N-TAG.ppm); passes only
with fail=0 ([crcheck] SCORE)."""
import os
import re
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "netsurf-suite"))
import drive  # noqa: E402  (Qmp, Image, Drive's pointer and keys)

OUT = os.environ["OUT_DIR"]
URL = os.environ.get("URL", "https://en.wikipedia.org/wiki/Web_browser")
TITLE_BAR = 40


class Args:
    out = OUT
    serial = os.path.join(OUT, "serial.log")
    qmp = os.path.join(OUT, "qmp.sock")


class Check(drive.Drive):
    QCODES = dict(drive.Drive.QCODES, **{"_": ("shift", "minus"), "?": ("shift", "slash"),
                                         "=": ("equal",), "&": ("shift", "7")})

    def check(self, ok, what, detail=""):
        detail = ("%s, " % detail if detail else "") + "t=%.0fs" % (time.time() - self.start)
        self.total += 1
        self.passed += bool(ok)
        print("[crcheck] %s %s (%s)" % ("PASS" if ok else "FAIL", what, detail), flush=True)
        return ok

    def shot(self, tag):
        self.shot_no += 1
        return self.qmp.screendump(os.path.join(OUT, "cr-%d-%s.ppm" % (self.shot_no, tag)))

    def window(self):
        m = re.search(r"\[graphics\.compositor\] window id=\d+ x=(-?\d+) y=(-?\d+) w=(\d+) h=(\d+) title=Chromium",
                      self.serial())
        return tuple(int(v) for v in m.groups()) if m else None

    def content(self, image, win):
        """The window's content area: (pixels changed from white, rows) in it."""
        x, y, w, h = win
        x0, y0 = x + 1, y + TITLE_BAR + 1
        rows = []
        for yy in range(y0, min(image.height, y + h - 1)):
            start = (yy * image.width + x0) * 3
            rows.append(image.pixels[start:start + (w - 2) * 3])
        return rows

    def not_white(self, rows):
        return sum(len(r) // 3 - r.count(b"\xff\xff\xff") for r in rows)

    def not_white_box(self, image, box):
        x0, y0, x1, y1 = box
        white, _ = image.find((255, 255, 255), box)
        return (x1 - x0) * (y1 - y0) - white

    def wheel(self, down, times):
        for _ in range(times):
            button = "wheel-down" if down else "wheel-up"
            self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": True, "button": button}}])
            self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": False, "button": button}}])
            time.sleep(0.15)

    def run(self):
        self.qmp = drive.Qmp(Args.qmp)
        if not self.wait(lambda: "[crtest] shell started" in self.serial(), 240, 2):
            self.check(False, "content_shell started")
            return
        win = self.wait(self.window, 120, 2)
        if win is None and "[motion] window id=1 opened" in self.serial():
            win = (48, 8, 800, 595)   # the line was cut by another process's log line
        if not self.check(win is not None, "its window is on the desktop", str(win)):
            return
        x, y, w, h = win
        self.use_usb_mouse()

        # The first page: hello.html's line of black text on white.
        def drawn():
            image = self.qmp.screendump(os.path.join(OUT, "probe.ppm"))
            black, _ = image.find((0, 0, 0), (x, y + TITLE_BAR + 40, x + w, y + h))
            return black if black > 200 else 0
        black = self.wait(drawn, 90, 3)
        self.shot("first")
        self.check(black, "the first page is drawn in the window", "%d black pixels" % (black or 0))

        # The address field: a click, select all, the URL, Enter.
        self.click(x + w // 2, y + TITLE_BAR + 20)
        self.qmp.keys("ctrl", "a")
        time.sleep(0.3)
        self.type_text(URL)
        self.qmp.keys("ret")
        before = self.serial()

        def loaded():
            image = self.qmp.screendump(os.path.join(OUT, "probe.ppm"))
            # Wikipedia's links are #3366cc; any site: most of the page not white.
            links, _ = image.find((0x33, 0x66, 0xcc), (x, y + TITLE_BAR + 40, x + w, y + h))
            busy = self.not_white(self.content(image, win))
            return (links, busy) if links > 300 or busy > w * h // 6 else None
        got = self.wait(loaded, 120, 3)
        page = self.shot("loaded")
        self.check(got is not None, "the typed URL loads and is drawn", "links/busy %s" % (got,))
        time.sleep(int(os.environ.get("SETTLE", "15")))   # its scripts and images
        page = self.shot("settled")

        # The wheel scrolls the page.
        rows_before = self.content(page, win)
        self.point(x + w // 2, y + h // 2)
        self.wheel(True, 5)
        time.sleep(2)
        after = self.shot("scrolled")
        rows_after = self.content(after, win)
        changed = sum(a != b for a, b in zip(rows_before[60:], rows_after[60:]))
        self.check(changed > len(rows_after) // 3, "the wheel scrolls the page", "%d rows changed" % changed)

        # Back to the top, then a key the page handles (End goes to the bottom).
        self.wheel(False, 5)
        time.sleep(1)
        self.click(x + w // 2, y + h // 2)   # focus the page
        top = self.content(self.shot("top"), win)
        self.qmp.keys("end")
        time.sleep(2)
        bottom = self.content(self.shot("end"), win)
        changed = sum(a != b for a, b in zip(top[60:], bottom[60:]))
        self.check(changed > len(bottom) // 3, "End scrolls the focused page", "%d rows changed" % changed)

        # Maximize (the frame's middle control): the window takes the work
        # area and the page is laid out again at the new size, so the screen
        # right of the old window shows page, not wallpaper.
        right = (x + w + 40, y + TITLE_BAR + 60, after.width - 40, y + TITLE_BAR + 260)
        wallpaper = self.not_white_box(after, right)
        self.click(x + w - 46 - 23, y + 20)
        time.sleep(4)
        big = self.shot("maximized")
        white, _ = big.find((255, 255, 255), right)
        area = (right[2] - right[0]) * (right[3] - right[1])
        self.check(white > area // 3, "maximize: the page fills the larger window",
                   "%d of %d white (wallpaper before: %d not white)" % (white, area, wallpaper))

        # Close (the frame's last control, now at the screen's right): the
        # window asks content_shell to close, and it exits.
        self.click(big.width - 8 - 23, 8 + 20)
        ended = self.wait(lambda: "[crtest] shell ended" in self.serial(), 30, 1)
        m = re.search(r"\[crtest\] shell ended (\d+)", self.serial())
        self.check(ended and m and m.group(1) == "0", "close: content_shell exits",
                   "status %s" % (m.group(1) if m else None))

        for line in self.serial()[len(before) - 2000 if len(before) > 2000 else 0:].splitlines():
            if ("instantos:" in line and "ET_MOUSE_MOVED" not in line and "type 2 action 0" not in line) or                     "User process crash" in line or "Unknown Instruction" in line:
                print("  " + line[:200])
        crash = "User process crash" in self.serial()
        self.check(not crash, "no process crashed")

    def score(self):
        print("[crcheck] SCORE pass=%d total=%d fail=%d" % (self.passed, self.total, self.total - self.passed),
              flush=True)
        return 0 if self.passed == self.total else 1


def main():
    c = Check(Args)
    try:
        c.run()
    finally:
        rc = c.score()
    return rc


if __name__ == "__main__":
    sys.exit(main())
