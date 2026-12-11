#!/usr/bin/env python3
"""GLFW's Zandex platform through LWJGL, checked in QEMU (tools/run-glfw-check.sh).

Boots the desktop with a disk whose /autorun.sh starts GlfwCheck.java
(tools/lwjgl-port/java): an OpenGL 3.2 core window through Mesa's EGL. Checks
the context and its first frame (GLFWCHECK lines in the serial log), the
window on screen, a click where it was made, a key with its text, the wheel,
then the pointer lock (L): the window turns green, the compositor hides the
pointer and the motion arrives as GLFW's virtual cursor; U gives it back and
the pointer is where it was. Escape ends it.

  python3 glfw_check.py --iso ISO --disk DISK --out OUT_DIR
"""
import os
import re
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "sdl-port"))
from check import Check, main_args  # noqa: E402

BLUE = (0x00, 0x80, 0xFF)
GREEN = (0x00, 0xCC, 0x33)


def near(rgb, want, slack=3):
    return all(abs(a - b) <= slack for a, b in zip(rgb, want))


def box_near(screen, want):
    """The bounding box of the pixels within a few steps of `want`."""
    x0, y0, x1, y1 = screen.width, screen.height, -1, -1
    px = screen.pixels
    for y in range(0, screen.height):
        row = y * screen.width * 3
        for x in range(0, screen.width, 2):
            i = row + x * 3
            if near((px[i], px[i + 1], px[i + 2]), want):
                x0, x1 = min(x0, x), max(x1, x)
                y0, y1 = min(y0, y), max(y1, y)
    return None if x1 < 0 else (x0, y0, x1 + 2, y1 + 1)


class GlfwCheck(Check):
    name = "glfw-check"

    def after(self, pattern, start, timeout):
        end = time.time() + timeout
        while time.time() < end:
            m = re.search(pattern, self.serial()[start:])
            if m:
                return m
            time.sleep(0.2)
        return None

    def mark(self):
        return len(self.serial())

    def body(self):
        m = self.wait_serial(r"GLFWCHECK platform=(\S+)", 600)
        if not self.check(bool(m) and m.group(1) == "zandex", "glfwInit picks the Zandex platform",
                          m.group(0) if m else "no platform line"):
            print(self.serial()[-3000:])
            return
        r = self.wait_serial(r"GLFWCHECK ready centre=(\w{6}) size=(\d+)x(\d+)", 300)
        ver = re.search(r"GLFWCHECK context version=(\d+)\.(\d+)[^\n]*", self.serial())
        self.check(bool(ver) and (int(ver.group(1)), int(ver.group(2))) >= (3, 2),
                   "an OpenGL 3.2+ core context through EGL", ver.group(0).strip() if ver else "")
        if not self.check(bool(r), "the first frames are drawn", r.group(0) if r else ""):
            print(self.serial()[-3000:])
            return
        self.check(near(bytes.fromhex(r.group(1)), BLUE) and r.group(2) == "320" and r.group(3) == "240",
                   "glReadPixels reads the clear colour of a 320x240 framebuffer", r.group(0))

        time.sleep(3)
        s = self.shot("window")
        box = box_near(s, BLUE)
        ok = box is not None and abs(box[2] - box[0] - 320) <= 2 and abs(box[3] - box[1] - 240) <= 2
        if not self.check(ok, "the window shows on screen, 320x240, blue", str(box)):
            return
        cx, cy = (box[0] + box[2]) // 2, (box[1] + box[3]) // 2
        wx, wy = cx - box[0], cy - box[1]

        # A click in the middle: GLFW's button callback at the content's point.
        start = self.mark()
        self.point(cx, cy)
        self.qmp.button(True)
        time.sleep(0.2)
        self.qmp.button(False)
        b = self.after(r"GLFWCHECK button 0 action=1 at (-?\d+),(-?\d+)", start, 20)
        self.check(bool(b) and abs(int(b.group(1)) - wx) <= 3 and abs(int(b.group(2)) - wy) <= 3,
                   "a left click arrives at the window's point", b.group(0) if b else "none")
        self.check(bool(self.after(r"GLFWCHECK button 0 action=0", start, 10)), "and its release")

        start = self.mark()
        self.qmp.keys("a")
        k = self.after(r"GLFWCHECK key key=65 scancode=4 action=1", start, 10)
        c = self.after(r"GLFWCHECK char 97", start, 10)
        self.check(bool(k) and bool(c), "A: GLFW_KEY_A (scancode = HID usage 4), then the character 'a'")
        start = self.mark()
        self.qmp.keys("shift", "1")
        c = self.after(r"GLFWCHECK char 33", start, 10)
        sh = self.after(r"GLFWCHECK key key=49 scancode=30 action=1 mods=1", start, 10)
        self.check(bool(c) and bool(sh), "Shift+1: GLFW_KEY_1 with GLFW_MOD_SHIFT, the character '!'")

        start = self.mark()
        self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": True, "button": "wheel-up"}}])
        self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": False, "button": "wheel-up"}}])
        w = self.after(r"GLFWCHECK scroll (-?\d+),(-?\d+)", start, 10)
        self.check(bool(w) and int(w.group(2)) > 0, "the wheel away from the user scrolls up (+y)",
                   w.group(0) if w else "none")

        # The pointer lock: L asks for GLFW_CURSOR_DISABLED.
        start = self.mark()
        self.qmp.keys("l")
        lk = self.after(r"GLFWCHECK locked at", start, 10)
        comp = self.after(r"pointer locked to window id=\d+", start, 10)
        self.check(bool(lk) and bool(comp), "L: GLFW_CURSOR_DISABLED, and the compositor locks the pointer")
        time.sleep(2)
        s = self.shot("locked")
        gbox = box_near(s, GREEN)
        self.check(gbox is not None and abs(gbox[2] - gbox[0] - 320) <= 2, "the window draws green while locked",
                   str(gbox))
        start = self.mark()
        self.steps(120, 60)
        time.sleep(1)
        moves = re.findall(r"GLFWCHECK moved (-?\d+),(-?\d+)", self.serial()[start:])
        last = (int(moves[-1][0]), int(moves[-1][1])) if moves else (0, 0)
        self.check(len(moves) >= 2 and last[0] >= 60 and last[1] >= 30,
                   "locked motion arrives as GLFW's virtual cursor (right and down)",
                   "%d moves, last %s" % (len(moves), last))
        # Far past the window's edge: still all the window's
        start = self.mark()
        self.steps(-1500, 0)
        time.sleep(1)
        moves = re.findall(r"GLFWCHECK moved (-?\d+),(-?\d+)", self.serial()[start:])
        self.check(bool(moves) and int(moves[-1][0]) < -400,
                   "motion goes on past the screen's edge (relative, not clamped by the window)",
                   str(moves[-1]) if moves else "none")
        focus = re.search(r"GLFWCHECK focus false", self.serial()[start:])
        self.check(not focus, "the window keeps the focus while locked")

        start = self.mark()
        self.qmp.keys("u")
        ul = self.after(r"GLFWCHECK unlocked", start, 10)
        comp = self.after(r"pointer unlocked", start, 10)
        self.check(bool(ul) and bool(comp), "U: GLFW_CURSOR_NORMAL, and the compositor gives the pointer back")
        time.sleep(1)
        start = self.mark()
        self.qmp.button(True)
        time.sleep(0.2)
        self.qmp.button(False)
        b = self.after(r"GLFWCHECK button 0 action=1 at (-?\d+),(-?\d+)", start, 10)
        self.check(bool(b) and abs(int(b.group(1)) - wx) <= 3 and abs(int(b.group(2)) - wy) <= 3,
                   "the pointer is back where it was locked (a click lands there)", b.group(0) if b else "none")

        start = self.mark()
        self.qmp.keys("esc")
        self.check(bool(self.after(r"GLFWCHECK bye", start, 30)), "Escape closes the window and ends GLFW")
        e = self.after(r"GLFWCHECK exit (\d+)", start, 30)
        self.check(bool(e) and e.group(1) == "0", "java exits 0", e.group(0) if e else "")
        crashes = self.serial().count("User process crash")
        self.check(crashes == 0, "no process crashed", "%d" % crashes)


if __name__ == "__main__":
    sys.exit(GlfwCheck(main_args()).run())
