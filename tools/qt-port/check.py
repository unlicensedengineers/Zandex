#!/usr/bin/env python3
"""Qt Widgets on Zandex through the zandex platform plugin, checked in QEMU
(tools/run-qt-check.sh).

Boots the desktop with a disk whose /autorun.sh runs /usr/bin/qt-check
(tools/qt-port/qt-check) with Qt in /usr; its "[qtcheck] ..." lines come
through the serial log as "QTCHECK [qtcheck] ...". Checks: the platform, the
window placed where Qt thinks it is (its green block found on a screendump),
a click and typing into a line edit, a combo box's list (a popup window) used
by keys, a button's click putting text on the clipboard, the window growing
itself (RequestResize), a menu (another popup) and the frame's close button.

  python3 check.py --iso ISO --disk DISK --out OUT_DIR
"""
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "sdl-port"))
from check import Check, main_args  # noqa: E402

GREEN = (0x12, 0xC4, 0x8B)


class QtCheck(Check):
    name = "qt-check"
    memory = "3G"
    smp = "2"

    def key(self, *names):
        self.qmp.cmd("send-key", keys=[{"type": "qcode", "data": n} for n in names])
        time.sleep(0.25)

    def type(self, text):
        for ch in text:
            self.key(ch)

    def click(self, x, y):
        self.point(x, y)
        self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": True, "button": "left"}}])
        time.sleep(0.1)
        self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": False, "button": "left"}}])
        time.sleep(0.4)

    def geometry(self):
        g = {}
        for m in re.finditer(r"\[qtcheck\] geom (\w+) (-?\d+) (-?\d+) (\d+) (\d+)", self.serial()):
            g[m.group(1)] = tuple(int(m.group(i)) for i in range(2, 6))
        return g

    def centre(self, g, part):
        x, y, w, h = g[part]
        return x + w // 2, y + h // 2

    def line(self, pattern, timeout=20):
        return self.wait_serial(r"QTCHECK \[qtcheck\] " + pattern, timeout)

    def body(self):
        p = self.line(r"platform (\S+)", 600)
        if not self.check(bool(p) and p.group(1) == "zandex", "Qt starts on the zandex platform",
                          p.group(0) if p else "no platform line"):
            print(self.serial()[-4000:])
            return
        if os.environ.get("QT_GL"):
            return self.gl_body()
        s = self.line(r"screen (\d+x\d+)")
        f = self.line(r"fonts (\d+), default ([^\n]*)")
        self.check(bool(f) and int(f.group(1)) > 3 and "Inter" in f.group(2), "fonts from /System/Assets/fonts",
                   f.group(0).split("] ")[1] if f else "no line")
        v = self.line(r"svg (\d+)x(\d+) (\d+) painted")
        self.check(bool(v) and v.group(1) == "64" and int(v.group(3)) > 100, "an SVG icon through the svg plugin",
                   v.group(0).split("] ")[1] if v else "no svg line")
        n = self.line(r"fetch (\w+) status (\d+), (\d+) bytes, ([^\n]*)", 90)
        tls = self.line(r"tls ([^\n]*)", 1)
        self.check(bool(n) and n.group(2) == "200" and int(n.group(3)) > 100 and n.group(4).strip() == "ok",
                   "an https request through Qt (OpenSSL)",
                   "%s; %s" % (tls.group(1).strip() if tls else "?", n.group(0).split("] ")[1] if n else "no fetch line"))
        if not self.check(bool(self.line(r"geom grow", 60)), "the window is shown", s.group(1) if s else ""):
            print(self.serial()[-4000:])
            return
        time.sleep(2)
        g = self.geometry()
        shot = self.shot("shown")
        box = shot.box_of(GREEN)
        mx, my, mw, mh = g["mark"]
        self.check(bool(box) and abs(box[0] - mx) <= 2 and abs(box[1] - my) <= 2 and abs(box[2] - (mx + mw)) <= 2,
                   "the window is drawn where Qt places it",
                   "green block at %s, Qt says (%d,%d %dx%d)" % (box, mx, my, mw, mh))

        self.click(*self.centre(g, "edit"))
        self.type("hello")
        self.key("ret")
        t = self.line(r"text (\S*)")
        self.check(bool(t) and t.group(1) == "hello", "a click and keys type into a line edit",
                   t.group(0).split("] ")[1] if t else "no text line")

        self.click(*self.centre(g, "combo"))
        time.sleep(1)
        self.shot("combo-open")
        self.key("down")
        self.key("down")
        self.key("ret")
        c = self.line(r"combo (\w+)")
        self.check(bool(c) and c.group(1) == "gamma", "a combo box's list (a popup) by keys",
                   c.group(0).split("] ")[1] if c else "no combo line")

        self.click(*self.centre(g, "button"))
        self.check(bool(self.line(r"copied")), "a button's click", "")

        before = re.findall(r"\[qtcheck\] size (\d+)x(\d+)", self.serial())
        self.click(*self.centre(g, "grow"))
        time.sleep(2)
        after = re.findall(r"\[qtcheck\] size (\d+)x(\d+)", self.serial())
        grown = after[-1] if after else None
        want = (int(before[-1][0]) + 100, int(before[-1][1]) + 60) if before else None
        self.check(bool(grown) and want and (int(grown[0]), int(grown[1])) == want,
                   "the window resizes itself", "%s -> %s" % (before[-1] if before else "?", grown))
        shot = self.shot("grown")
        box2 = shot.box_of(GREEN)
        self.check(bool(box2) and box and box2[2] - box2[0] >= (box[2] - box[0]) + 90,
                   "and is drawn at the new size", "green block %s" % (box2,))

        self.key("alt", "f")
        time.sleep(1)
        self.shot("menu")
        self.key("ret")
        self.check(bool(self.line(r"menu hello")), "a menu (a popup) by keys", "")

        fx, fy, fw, fh = self.geometry()["frame"]
        g2 = self.geometry()
        if grown:
            fw = int(grown[0]) + 2   # the frame is the content and a 1 px border each side
        # The frame's close button: the right 46 px of its 40 px title bar.
        self.click(fx + fw - 23, fy + 20)
        e = self.line(r"exit (\d+)", 30)
        self.check(bool(e) and e.group(1) == "0", "the frame's close button ends it",
                   e.group(0).split("] ")[1] if e else "frame %s" % (g2.get("frame"),))
        clip = self.wait_serial(r"QTCHECK clip: ([^\n]*)", 30)
        self.check(bool(clip) and clip.group(1).strip() == "from qt: hello", "the clipboard holds Qt's text",
                   clip.group(1).strip() if clip else "no clip line")
        log = self.serial()
        crashes = log.count("User process crash")
        self.check(crashes == 0, "no process crashed", "%d" % crashes)

    # QT_GL=1 (QT_ARGS=--gl): a QOpenGLWindow through Mesa's EGL on the
    # InstantOS platform (softpipe in QEMU): its frames are buffers the
    # compositor shows as they are.
    def gl_body(self):
        c = self.line(r"gl context ([^\n]*)", 120)
        self.check(bool(c), "an OpenGL context from the zandex platform (EGL)",
                   c.group(1).strip() if c else "no context line")
        d = self.line(r"gl drawn (\d+)x(\d+) centre=(\w{6}) corner=(\w{6})", 180)
        self.check(bool(d) and d.group(3) == "ff0000" and d.group(4) == "2a9d8f",
                   "the window draws: red square on teal (read back)", d.group(0).split("] ")[1] if d else "no line")
        f = self.line(r"gl frames (\d+) in 8 s", 120)
        self.check(bool(f) and int(f.group(1)) >= 3, "frames go on (eglSwapBuffers to the compositor)",
                   f.group(0).split("] ")[1] if f else "no frames line")
        time.sleep(3)
        shot = self.shot("gl")
        box = shot.box_of((0x2A, 0x9D, 0x8F))
        ok = box is not None and abs((box[2] - box[0]) - 400) <= 2 and abs((box[3] - box[1]) - 300) <= 2
        self.check(ok, "the compositor shows the GL window, 400x300 of teal", "%s" % (box,))
        crashes = self.serial().count("User process crash")
        self.check(crashes == 0, "no process crashed", "%d" % crashes)


if __name__ == "__main__":
    sys.exit(QtCheck(main_args()).run())
