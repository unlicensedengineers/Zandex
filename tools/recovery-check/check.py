#!/usr/bin/env python3
"""The desktop's recovery after a crash (login's superviseCompositor), in QEMU.

Boots build/iboot.iso on an ext4 disk of make-disk.sh (an account, maya),
opens Files and a terminal, crashes the compositor and checks that it comes
back with both windows and the same session; that screenshots do not crash
it; that a locked desktop comes back locked; and that a desktop that keeps
crashing goes to the software backend and is then left alone.

  python check.py --iso ISO --disk EXT4.img --out DIR [--gl]
"""
import argparse
import os
import re
import struct
import sys
import time
import zlib
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "motion-check"))
import check as motion  # noqa: E402


class Recovery(motion.Check):
    LOGIN = ()   # the disk's own account

    def crash_and_back(self, what, n, act, timeout):
        act()
        ok = self.wait_serial(r"\[login\] the desktop crashed: starting it again", timeout, n)
        self.check(ok, "%s: login notices the crash" % what)
        ok = self.wait_serial(r"ready again after a crash", timeout, n)
        self.check(ok, "%s: the desktop is back" % what)
        after = re.findall(r"\[greeter\] after a crash: [^\n]*", self.serial())
        return after[-1].strip() if len(after) >= n else "no session line"

    def shot(self, name):
        image = super().shot(name)
        rows = b"".join(b"\0" + bytes(image.pixels[y * image.width * 3:(y + 1) * image.width * 3])
                        for y in range(image.height))
        chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
        with open(os.path.join(self.args.out, "%s.png" % name), "wb") as f:
            f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", image.width, image.height, 8, 2, 0, 0, 0))
                    + chunk(b"IDAT", zlib.compress(rows, 1)) + chunk(b"IEND", b""))
        return image

    def crash(self, seconds, name):
        self.type_text("sh /u.sh %d %s" % (seconds, name))
        self.keys("ret", wait=0.2)

    def drive(self):
        slow = 5 if self.gl else 1
        t = 40 * slow
        self.check(self.wait_serial(r"\[greeter\] signed in maya", t), "maya is signed in")
        self.wait_serial(r"\[recovery\] watching", t)
        self.shot("signed-in")
        self.qmp.keys("meta_l", "f")
        self.check(self.wait_serial(r"title=Files\n", t), "Files opens")
        time.sleep(2 * slow)
        self.qmp.keys("meta_l", "t")
        self.check(self.wait_serial(r"title=Terminal\n", t), "a terminal opens")
        time.sleep(3 * slow)
        before = self.shot("before")

        line = self.crash_and_back("first crash", 1, lambda: self.crash(0, "1"), t)
        self.check("desktop, signed in maya" in line, "first crash: still signed in", line)
        time.sleep(2 * slow)
        after = self.shot("after")
        w = self.window("Files")
        if w:
            x, y, ww, h = w[1:]
            box = (x + 2, y + 60, x + 26, y + h - 40)   # Files' edge left of the terminal
            total = ((box[2] - box[0]) // 3 + 1) * ((box[3] - box[1]) // 3 + 1)
            self.check(difference(before, after, box) / total < 4, "Files is drawn as before without having painted",
                       "mean difference %.1f" % (difference(before, after, box) / total))
        for i in range(3):
            self.keys("print", wait=1.0 * slow)
        self.wait_serial(r"screenshot saved", t, 3)
        self.shot("screenshots")
        self.check(self.count(r"the desktop crashed") == 1 and self.count(r"screenshot saved") >= 3,
                   "three screenshots do not crash it")

        def lock():
            self.crash(12 * slow, "2")
            for i in range(3):   # (a key can come while a slow frame is drawn)
                time.sleep(1.0)
                self.qmp.keys("meta_l", "l")
                if self.wait_serial(r"\[greeter\] locked", 3 * slow):
                    break
            self.shot("locked")
        line = self.crash_and_back("crash while locked", 2, lock, t)
        self.check("locked" in line, "a locked desktop comes back locked", line)
        time.sleep(1.5 * slow)
        self.shot("locked-after")
        self.qmp.keys("shift", "a")
        self.type_text("ster2026")
        self.keys("ret", wait=2.0 * slow)
        self.shot("unlocked")
        self.check(self.count(r"\[greeter\] signed in maya") == 2, "the password unlocks it")

        self.type_text("sh /u.sh 0 loop")
        self.keys("ret", wait=0)
        self.check(self.wait_serial(r"starting it again, without the GPU", t), "a third quick crash: software")
        self.check(self.wait_serial(r"keeps crashing: not started again", 60 * slow), "a sixth: login stops")
        self.check("KERNEL PANIC" not in self.serial() and self.count("User process crash") == 0, "nothing else crashed")


def difference(a, b, box):
    return motion.difference(a, b, box)


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("--iso", required=True)
    p.add_argument("--disk", required=True)
    p.add_argument("--out", required=True)
    p.add_argument("--qemu", default=r"C:\Program Files\qemu\qemu-system-x86_64.exe")
    p.add_argument("--firmware", default=r"C:\Program Files\qemu\share")
    p.add_argument("--qmp-port", type=int, default=45521)
    p.add_argument("--gl", action="store_true")
    a = p.parse_args()
    a.code_name, a.vars_name, a.whpx = "edk2-x86_64-code.fd", "edk2-i386-vars.fd", True
    sys.exit(Recovery(a).run())
