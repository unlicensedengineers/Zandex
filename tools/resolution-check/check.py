#!/usr/bin/env python3
"""Settings > Display's resolution picker (plans/display-modes.md), in QEMU.

Boots build/iboot.iso on tools/recovery-check/make-disk.sh's disk (an
account, maya) with virtio-vga and, over QMP like a user: opens Files and
Settings > Display, picks 1024 x 576 and does not answer (the old size comes
back after 15 s), maximizes Settings, picks it again and keeps it; no window may
be lost on the way, nor lie off the screen. Then it boots the same disk again,
which must start at the kept size, and takes the setting back in a terminal. The screen's size is what
QEMU's screendump says.

  python check.py --iso ISO --disk EXT4.img --out DIR [--gl]
"""
import argparse
import importlib.util
import os
import re
import sys
import time
HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("recovery", os.path.join(HERE, "..", "recovery-check", "check.py"))
recovery = importlib.util.module_from_spec(spec)
spec.loader.exec_module(recovery)

READY = r"ready at the new resolution"
SMALL, OWN = (1024, 576), (1280, 720)


class Resolution(recovery.Recovery):
    second = False
    LOGIN = ("-vga", "none", "-device", "virtio-vga")   # (the disk's account signs in by itself)

    def __init__(self, args):
        super().__init__(args)
        self.serial_path = os.path.join(args.out, "boot%d.serial.log" % (2 if self.second else 1))

    def size(self, name):
        image = self.shot(name)
        return image.width, image.height

    def is_size(self, want, name, what):
        got = self.size(name)
        return self.check(got == want, what, "%dx%d" % got)

    # The last window line of `title`: (x, y, w, h). The compositor writes it
    # in pieces, so another program's line can land between two of them.
    def place(self, title):
        other = r"(?:\[[^\n]*\n)?"
        found = re.findall(other.join((r"window id=\d+", r" x=", r"(-?\d+)", r" y=", r"(-?\d+)", r" w=", r"(\d+)",
                                       r" h=", r"(\d+)", r" title=", title + r"\n")), self.serial())
        return tuple(int(v) for v in found[-1]) if found else None

    # Opens the picker and takes the entry `steps` further.
    def pick(self, key, steps, place):
        self.click_at(*place)
        time.sleep(0.8 * self.slow)
        self.shot("list-%s" % key)
        self.keys(*([key] * steps), wait=0.2)
        self.keys("ret", wait=0)

    def drive(self):
        self.slow = 5 if self.gl else 1
        t = 40 * self.slow
        if self.second:
            return self.drive_second(t)
        self.check(self.wait_serial(r"\[greeter\] signed in maya", t), "maya is signed in")
        self.is_size(OWN, "start", "the display starts at its own size")
        self.qmp.keys("meta_l", "f")
        self.check(self.wait_serial(r"title=Files\n", t), "Files opens")
        self.qmp.keys("meta_l", "t")
        self.check(self.wait_serial(r"title=Terminal\n", t), "a terminal opens")
        time.sleep(3 * self.slow)
        self.settings(t)
        if self.args.look:
            return
        places = {title: self.place(title) for title in ("Files", "Terminal", "Settings")}
        steps = 1     # the display's own size, then 1024 x 576
        x, y, w, h = self.place("Settings")
        self.pick("down", steps, (x + w - 155, y + 503))
        self.check(self.wait_serial(READY, t, 1), "the desktop starts again at the size picked")
        time.sleep(3 * self.slow)
        self.is_size(SMALL, "tried", "the screen has it")
        for title in ("Files", "Terminal", "Settings"):
            p = self.place(title)
            self.check(p and p[0] >= 0 and p[1] >= 0 and p[0] + p[2] <= SMALL[0] and p[1] + p[3] <= SMALL[1],
                       "%s is kept, on the screen" % title, str(p))
        self.check(self.wait_serial(READY, 30 * self.slow, 2), "unanswered, the old size comes back")
        time.sleep(3 * self.slow)
        self.is_size(OWN, "reverted", "on the screen too")
        for title, p in places.items():
            self.check(self.place(title) == p, "%s is where it was" % title, "%s, was %s" % (self.place(title), p))

        x, y, w, h = self.place("Settings")
        self.click_at(x + w - 69, y + 20)       # the maximize control
        time.sleep(2 * self.slow)
        self.shot("maximized")
        self.pick("down", steps, self.args.select)
        self.check(self.wait_serial(READY, t, 3), "picked again")
        time.sleep(3 * self.slow)
        self.shot("before-keep")
        self.keys("ret")     # Keep changes, the default button
        time.sleep(18 * (1 if not self.gl else 2))
        self.check(self.count(READY) == 3, "kept, it stays")
        self.is_size(SMALL, "kept", "at the size picked")
        p = self.place("Settings")
        self.check(p and p[0] == 8 and p[1] == 8 and p[2] == SMALL[0] - 18, "a maximized window fills the new screen", str(p))
        self.quiet()

    def settings(self, t):
        self.keys("meta_l", wait=1.0 * self.slow)
        self.type_text("settings")
        time.sleep(1 * self.slow)
        self.keys("ret")
        if not self.wait_serial(r"title=Settings\n", t):
            self.check(False, "Settings opens")
            return
        time.sleep(2 * self.slow)
        self.qmp.keys("ctrl", "f")
        time.sleep(0.5)
        self.type_text("resolution")
        time.sleep(1 * self.slow)
        self.keys("ret")
        self.check(self.wait_serial(r"\[settings\] page display", t), "Settings shows Display")
        time.sleep(2.5 * self.slow)     # (the row's tint goes)
        self.shot("display-page")

    def drive_second(self, t):
        self.check(self.wait_serial(r"\[graphics\.compositor\] resolution %dx%d\n" % SMALL, t), "the next boot takes the size kept")
        self.is_size(SMALL, "second-boot", "from its first picture")
        self.check(self.count(READY) == 0, "without starting the desktop twice")
        self.wait_serial(r"\[greeter\] signed in maya", t)
        time.sleep(3 * self.slow)
        self.qmp.keys("meta_l", "t")
        self.wait_serial(r"title=Terminal\n", t)
        time.sleep(3 * self.slow)
        self.type_text("setting delete display.resolution")
        self.keys("ret")
        self.check(self.wait_serial(READY, t, 1), "without the setting the desktop goes to the display's own size")
        time.sleep(3 * self.slow)
        self.is_size(OWN, "own", "is back")
        self.quiet()

    def quiet(self):
        self.check("KERNEL PANIC" not in self.serial() and self.count("User process crash") == 0 and
                   self.count(r"the desktop crashed") == 0, "nothing crashed")


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--iso", required=True)
    p.add_argument("--disk", required=True)
    p.add_argument("--out", required=True)
    p.add_argument("--qemu", default=r"C:\Program Files\qemu\qemu-system-x86_64.exe")
    p.add_argument("--firmware", default=r"C:\Program Files\qemu\share")
    p.add_argument("--qmp-port", type=int, default=45531)
    p.add_argument("--gl", action="store_true")
    p.add_argument("--look", action="store_true", help="stop at the Display page")
    p.add_argument("--select", type=lambda s: tuple(int(v) for v in s.split(",")), default=(1090, 511),
                   help="where the picker is once Settings is maximized")
    a = p.parse_args()
    a.code_name, a.vars_name, a.whpx = "edk2-x86_64-code.fd", "edk2-i386-vars.fd", True
    failed = Resolution(a).run()
    if not a.look:
        again = Resolution
        again.second = True
        failed |= again(a).run()
    sys.exit(failed)
