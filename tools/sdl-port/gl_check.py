#!/usr/bin/env python3
"""SDL2's OpenGL on Zandex, checked in QEMU (SDL_GL=1 tools/run-sdl-check.sh).

Boots the desktop with a disk whose /autorun.sh starts /sdltest/sdl-gl-check
(tools/sdl-port/sdl_gl_check.c): an OpenGL ES 2.0 window, a desktop OpenGL
2.1 window and SDL's opengles2 renderer, all through Mesa's EGL (softpipe in
QEMU). Checks what each read back (SDLGL lines in the serial log) and that the
compositor shows each window's colours, then Escape.

  python3 gl_check.py --iso ISO --disk DISK --out OUT_DIR
"""
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from check import Check, main_args  # noqa: E402

ES2_BLUE, ES2_RED = (0x00, 0x80, 0xFF), (0xFF, 0x00, 0x00)
GL_YELLOW, GL_GREEN = (0xFF, 0xCC, 0x00), (0x00, 0xAA, 0x44)
R_MAGENTA, R_WHITE = (0xC8, 0x00, 0xC8), (0xFF, 0xFF, 0xFF)


def close(hexrgb, rgb, slack=2):
    got = bytes.fromhex(hexrgb)
    return all(abs(a - b) <= slack for a, b in zip(got, rgb))


def count_in(screen, rgb, box):
    x0, y0, x1, y1 = box
    needle, n = bytes(rgb), 0
    for y in range(y0, y1):
        row = screen.pixels[(y * screen.width + x0) * 3:(y * screen.width + x1) * 3]
        n += sum(1 for i in range(0, len(row), 3) if row[i:i + 3] == needle)
    return n


class GlCheck(Check):
    name = "sdl-gl-check"

    def body(self):
        m = self.wait_serial(r"SDLGL video=(\S+)", 300)
        if not self.check(bool(m) and m.group(1) == "zandex", "SDL starts with Zandex's video driver",
                          m.group(0) if m else "no SDLGL line"):
            return
        r = self.wait_serial(r"SDLGL ready es2=(\d) gl=(\d) renderer=(\d)", 240)
        log = self.serial()
        for line in re.findall(r"SDLGL [^\n]*(?:context|failed|missing)[^\n]*", log):
            print("  " + line.strip(), flush=True)
        if not self.check(bool(r), "all three windows set up", r.group(0) if r else "no ready line"):
            return

        es2 = re.search(r"SDLGL es2 centre=(\w{6}) corner=(\w{6})", log)
        self.check(r.group(1) == "1" and bool(re.search(r"SDLGL es2 context version=OpenGL ES [23]\.\d[^\n]*linked=1", log)),
                   "an OpenGL ES 2-compatible context with a linked shader program")
        self.check(bool(es2) and close(es2.group(1), ES2_RED) and close(es2.group(2), ES2_BLUE),
                   "ES 2 draws the red triangle on blue", es2.group(0) if es2 else "")
        gl = re.search(r"SDLGL gl centre=(\w{6}) corner=(\w{6})", log)
        ver = re.search(r"SDLGL gl context version=(\d+)\.(\d+)", log)
        self.check(r.group(2) == "1" and bool(ver) and (int(ver.group(1)), int(ver.group(2))) >= (2, 1),
                   "a desktop OpenGL 2.1+ compatibility context", ver.group(0) if ver else "")
        self.check(bool(gl) and close(gl.group(1), GL_GREEN) and close(gl.group(2), GL_YELLOW),
                   "desktop GL draws glBegin's green triangle on yellow", gl.group(0) if gl else "")
        rn = re.search(r"SDLGL renderer drawn name=(\S+)", log)
        self.check(r.group(3) == "1" and bool(rn) and rn.group(1) == "opengles2",
                   "SDL's opengles2 renderer", rn.group(0) if rn else "")

        # The compositor cascades the windows: check the top one, then press N
        # (the program closes it) to bring the next up.
        time.sleep(4)  # a few more presents (softpipe is slow)
        steps = (("renderer", R_MAGENTA, R_WHITE, "renderer"), ("GL 2.1", GL_YELLOW, GL_GREEN, "gl"),
                 ("ES 2", ES2_BLUE, ES2_RED, None))
        for name, outer, inner, closes in steps:
            s = self.shot("window-" + name.replace(" ", "").lower())
            box = s.box_of(outer)
            ok = box is not None and box[2] - box[0] == 240 and box[3] - box[1] == 180
            inside = count_in(s, inner, box) if box else 0
            self.check(ok and inside > 1000, "the %s window shows on screen, 240x180, with its shape" % name,
                       "%s, %d inner pixels" % (box, inside))
            if closes:
                self.qmp.keys("n")
                self.wait_serial(r"SDLGL closed " + closes, 30)
                time.sleep(3)  # the next window's presents, the close animation

        self.qmp.keys("esc")
        self.check(bool(self.wait_serial(r"SDLGL bye", 30)), "Escape ends the program cleanly")
        time.sleep(2)
        crashes = self.serial().count("User process crash")
        self.check(crashes == 0, "no process crashed", "%d" % crashes)


if __name__ == "__main__":
    sys.exit(GlCheck(main_args()).run())
