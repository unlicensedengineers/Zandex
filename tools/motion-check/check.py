#!/usr/bin/env python3
"""Motion (graphics-compositor/src/motion.cpp), checked in QEMU.

Boots the system image (build/iboot.iso) on an empty ext4 root disk and,
over QMP like a user: opens a terminal (it fades in), slows every animation
ten times with `setting set motion.slowdown 10`, then catches each one
half-way in a screendump and checks its end in the log: Files opening,
minimized and restored from its taskbar tile, closed with Escape; the start
menu, the clipboard history (Super+V) and the sound popup opening and
closing. Then it turns Animation effects off in Settings › Accessibility ›
Visual effects and checks that Files opens and closes without any.

  python check.py --qemu QEMU.exe --firmware DIR --iso ISO --disk EXT4.img --out OUT_DIR [--whpx] [--gl]

`--gl` writes `gl` to /display.cfg on the disk first: the GL backend on the
kernel's emulation (softpipe, frames read back), the PC's path. Its frames
are slow there, so fewer of them are asked for.
"""
import argparse
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "netsurf-suite"))
from drive import Qmp  # noqa: E402

QCODES = {" ": ("spc",), ".": ("dot",), "/": ("slash",), "-": ("minus",), ",": ("comma",)}
SLOW = 10


def pixel(img, x, y):
    i = (y * img.width + x) * 3
    return tuple(img.pixels[i:i + 3])


def luma(img, x, y):
    r, g, b = pixel(img, x, y)
    return (299 * r + 587 * g + 114 * b) // 1000


def difference(a, b, box):
    x0, y0, x1, y1 = box
    total = 0
    for y in range(y0, y1, 3):
        for x in range(x0, x1, 3):
            total += max(abs(p - q) for p, q in zip(pixel(a, x, y), pixel(b, x, y)))
    return total


class Check:
    LOGIN = ("-fw_cfg", "name=opt/instantos/autologin,string=root")   # who is signed in

    def __init__(self, args):
        self.args = args
        self.serial_path = os.path.join(args.out, "motion.serial.log")
        self.passed = self.failed = 0
        self.shots = 0
        self.pointer = None
        self.gl = args.gl

    def serial(self):
        try:
            with open(self.serial_path, "rb") as f:
                return f.read().decode("latin-1")
        except OSError:
            return ""

    def count(self, pattern):
        return len(re.findall(pattern, self.serial()))

    def wait_serial(self, pattern, timeout, count=1):
        end = time.time() + timeout
        while time.time() < end:
            if self.count(pattern) >= count:
                return True
            time.sleep(0.05)
        return False

    def check(self, ok, name, detail=""):
        print("[motion] %s: %s%s" % ("PASS" if ok else "FAIL", name, (" (%s)" % detail) if detail else ""), flush=True)
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        return ok

    def shot(self, name):
        self.shots += 1
        return self.qmp.screendump(os.path.abspath(os.path.join(self.args.out, "motion-%02d-%s.ppm" % (self.shots, name))))

    def steps(self, dx, dy):
        while dx or dy:
            sx = max(-40, min(40, dx))
            sy = max(-40, min(40, dy))
            self.qmp.move(sx, sy)
            dx -= sx
            dy -= sy
            time.sleep(0.05)

    def point(self, x, y):
        if self.pointer is None:
            self.steps(-4000, -4000)
            time.sleep(0.3)
            self.pointer = (0, 0)
        self.steps(x - self.pointer[0], y - self.pointer[1])
        self.pointer = (x, y)
        time.sleep(0.3)

    def click_at(self, x, y):
        self.point(x, y)
        for down in (True, False):
            self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": down, "button": "left"}}])
            time.sleep(0.08)

    def type_text(self, text):
        for ch in text:
            keys = (ch.lower(),) if ch.isalnum() else QCODES[ch]
            self.qmp.keys(*keys)
            time.sleep(0.08)

    def keys(self, *names, wait=0.3):
        for name in names:
            self.qmp.keys(name)
            time.sleep(wait)

    def wsl_path(self, path):
        if os.name != "nt":
            return path
        return subprocess.run(["wsl.exe", "-e", "wslpath", "-a", path.replace("\\", "/")],
                              capture_output=True, text=True).stdout.strip()

    def run(self):
        a = self.args
        os.makedirs(a.out, exist_ok=True)
        open(self.serial_path, "wb").close()
        if a.gl:
            cfg = os.path.abspath(os.path.join(a.out, "display.cfg"))
            with open(cfg, "w") as f:
                f.write("gl\n")
            base = ["wsl.exe", "-e", "/sbin/debugfs"] if os.name == "nt" else ["debugfs"]
            subprocess.run(base + ["-w", "-f", "-", self.wsl_path(os.path.abspath(a.disk))],
                           input='rm /display.cfg\nwrite "%s" /display.cfg\n' % self.wsl_path(cfg),
                           capture_output=True, text=True)
        vars_path = os.path.join(a.out, "vars.fd")
        with open(os.path.join(a.firmware, a.vars_name), "rb") as src, open(vars_path, "wb") as dst:
            dst.write(src.read())
        qmp_addr = "tcp:127.0.0.1:%d" % a.qmp_port
        cmd = [a.qemu,
               "-drive", "if=pflash,format=raw,readonly=on,file=%s" % os.path.join(a.firmware, a.code_name),
               "-drive", "if=pflash,format=raw,file=%s" % vars_path,
               "-drive", "file=%s,media=cdrom" % a.iso,
               "-drive", "id=disk0,file=%s,if=none,format=raw" % os.path.abspath(a.disk),
               "-device", "ich9-ahci,id=ahci", "-device", "ide-hd,drive=disk0,bus=ahci.0",
               "-device", "qemu-xhci,id=usb", "-device", "usb-kbd,bus=usb.0", "-device", "usb-mouse,bus=usb.0",
               "-audiodev", "none,id=snd0", "-device", "ich9-intel-hda", "-device", "hda-output,audiodev=snd0",
               "-m", "2G", "-smp", "2", "-display", "none", "-monitor", "none",
               "-qmp", "%s,server=on,wait=off" % qmp_addr,
               *self.LOGIN,
               "-serial", "file:%s" % self.serial_path, "-no-reboot"]
        cmd += ["-accel", "whpx,kernel-irqchip=off"] if a.whpx else ["-accel", "kvm", "-cpu", "max,+tsc"]
        qemu = subprocess.Popen(cmd)
        try:
            self.qmp = Qmp(qmp_addr)
            self.check(self.wait_serial(r"\[graphics\.compositor\] ready", 180), "the desktop is up")
            if a.gl:
                self.check(self.wait_serial(r"\[graphics\.compositor\] backend: gl", 5), "on the GL backend",
                           (re.findall(r"backend: [^\n]*", self.serial()) or ["no backend line"])[-1])
            time.sleep(3)
            self.drive()
        finally:
            try:
                self.qmp.cmd("quit")
            except Exception:
                pass
            try:
                qemu.wait(15)
            except Exception:
                qemu.kill()
        print("[motion] SCORE pass=%d fail=%d" % (self.passed, self.failed), flush=True)
        return 0 if self.failed == 0 else 1

    def window(self, title):
        found = re.findall(r"window id=(\d+) x=(-?\d+) y=(-?\d+) w=(\d+) h=(\d+) title=%s\n" % re.escape(title), self.serial())
        return tuple(int(v) for v in found[-1]) if found else None

    # Waits for `thing what: starts`, a screendump `delay` s later, then
    # the end line; returns (the picture, the end's ms and frames) or None.
    def caught(self, thing, what, name, n=1, delay=0.5, timeout=20):
        start = r"%s %s: starts" % (thing, what)   # (another program's line may split it)
        if not self.wait_serial(start, timeout, n):
            self.check(False, "%s %s: it starts" % (name, what))
            return None
        time.sleep(delay)
        mid = self.shot("%s-%s" % (name.replace(" ", "-"), what))
        end = r"%s %s in (\d+) ms, (\d+) frames" % (thing, what)
        if not self.wait_serial(end, timeout, n):
            self.check(False, "%s %s: it ends" % (name, what))
            return None
        ms, frames = (int(v) for v in re.findall(end, self.serial())[n - 1])
        return mid, ms, frames

    # How far `mid` is from `before` toward `after` (pixel differences).
    def between(self, name, before, mid, after, box):
        whole = difference(before, after, box)
        if whole == 0:
            return self.check(False, "%s: half-way" % name, "the start and end look alike")
        frac = difference(before, mid, box) / whole
        rest = difference(mid, after, box) / whole
        # (a thing that also slides differs from both ends: up to 130%)
        return self.check(0.08 < frac < 1.3 and rest > 0.03, "%s: caught half-way" % name,
                          "%.0f%% from the start, %.0f%% from the end" % (100 * frac, 100 * rest))

    def timed(self, name, result, expect_ms):
        if not result:
            return
        _, ms, frames = result
        self.check(ms >= expect_ms * 0.9 and frames >= (2 if self.gl else 6), "%s: takes its time" % name,
                   "%d ms (%d expected), %d frames" % (ms, expect_ms, frames))

    # The GL backend on softpipe draws about a frame a second: no slowing
    # down, no pictures half-way; each motion must run, end, and leave the
    # screen right.
    def drive_gl(self):
        self.qmp.keys("meta_l", "t")
        self.check(self.wait_serial(r"window id=\d+ opened in \d+ ms", 90), "the terminal fades in")
        time.sleep(3)
        self.qmp.keys("meta_l", "f")
        if not self.check(self.wait_serial(r"title=File Browser\n", 90), "Files opens"):
            return
        fid = self.window("File Browser")[0]
        self.check(self.wait_serial(r"window id=%d opened in \d+ ms" % fid, 90), "Files fades in")
        time.sleep(5)
        files = self.shot("gl-files")
        self.keys("esc", wait=0)
        self.check(self.wait_serial(r"window id=%d closed in \d+ ms" % fid, 90), "Files fades out")
        time.sleep(5)
        closed = self.shot("gl-closed")
        x, y, w, h = self.window("File Browser")[1:]
        box = (x + 40, y + 60, x + w - 40, y + h - 40)
        self.check(difference(files, closed, box) > 0, "and is gone from the screen")
        self.keys("meta_l", wait=0)
        self.check(self.wait_serial(r"start menu opened in \d+ ms", 90), "the start menu slides in")
        time.sleep(3)
        self.keys("esc", wait=0)
        self.check(self.wait_serial(r"start menu closed in \d+ ms", 90), "and out")
        time.sleep(4)
        after = self.shot("gl-start-closed")
        self.check(difference(closed, after, (40, 200, 560, 600)) < 500, "leaving the screen as it was",
                   "%d" % difference(closed, after, (40, 200, 560, 600)))
        self.check("User process crash" not in self.serial() and "Unknown Instruction" not in self.serial(),
                   "no program crashed")

    def drive(self):
        if self.gl:
            return self.drive_gl()
        height = 720
        bar_y = height - 12 - 26

        # A terminal fades in at the normal speed.
        self.qmp.keys("meta_l", "t")
        ok = self.wait_serial(r"title=Terminal\n", 20) and \
            self.wait_serial(r"\[motion\] window id=\d+ opened in \d+ ms, \d+ frames", 15)
        self.check(ok, "a new window (the terminal) fades in",
                   (re.findall(r"\[motion\] window id=\d+ opened[^\n]*", self.serial()) or ["no line"])[-1])
        time.sleep(1.5)
        self.type_text("setting set motion.slowdown %d" % SLOW)
        self.keys("ret", wait=1.5)
        desktop = self.shot("before-files")

        # Files: opening (1.8 s now).
        self.qmp.keys("meta_l", "f")
        if not self.wait_serial(r"title=File Browser\n", 20):
            self.check(False, "Files opens")
            return
        fid, fx, fy, fw, fh = self.window("File Browser")
        box = (fx + 40, fy + 60, fx + fw - 40, fy + fh - 40)
        r = self.caught(r"window id=%d" % fid, "opened", "Files", delay=0.45)
        time.sleep(0.5)
        files = self.shot("files")
        if r:
            self.between("Files opening", desktop, r[0], files, box)
        self.timed("Files opening", r, 180 * SLOW)

        # Minimized from its taskbar tile (it is the focused app), restored.
        tile = (592, bar_y)   # Terminal, Files, Wallpapers, Cube, Web
        self.click_at(*tile)
        r = self.caught(r"window id=%d" % fid, "minimized", "Files", delay=0.45)
        time.sleep(0.5)
        gone = self.shot("files-minimized")
        if r:
            self.between("Files minimizing", files, r[0], gone, box)
        self.timed("Files minimizing", r, 200 * SLOW)
        self.click_at(*tile)
        r = self.caught(r"window id=%d" % fid, "restored", "Files", delay=0.45)
        time.sleep(0.5)
        back = self.shot("files-restored")
        if r:
            self.between("Files restoring", gone, r[0], back, box)
        self.timed("Files restoring", r, 200 * SLOW)

        # Closed: its picture fades out.
        self.keys("esc", wait=0)
        r = self.caught(r"window id=%d" % fid, "closed", "Files", delay=0.3)
        time.sleep(0.5)
        closed = self.shot("files-closed")
        if r:
            self.between("Files closing", back, r[0], closed, box)
        self.timed("Files closing", r, 140 * SLOW)

        # The start menu (a tap of Super), then Escape.
        before = self.shot("before-start")
        self.keys("meta_l", wait=0)
        r = self.caught("start menu", "opened", "start menu", delay=0.45)
        time.sleep(0.5)
        menu = self.shot("start-open")
        card = (40, 200, 560, bar_y - 60)
        if r:
            self.between("the start menu opening", before, r[0], menu, card)
        self.timed("the start menu opening", r, 170 * SLOW)
        self.keys("esc", wait=0)
        r = self.caught("start menu", "closed", "start menu", delay=0.3)
        time.sleep(0.5)
        if r:
            self.between("the start menu closing", menu, r[0], self.shot("start-closed"), card)
        self.timed("the start menu closing", r, 120 * SLOW)

        # The clipboard history (Super+V; empty, so a short card), Escape.
        self.qmp.keys("meta_l", "v")
        r = self.caught("clipboard history", "opened", "clipboard history", delay=0.45)
        self.timed("the clipboard history opening", r, 170 * SLOW)
        time.sleep(0.5)
        self.keys("esc", wait=0)
        r = self.caught("clipboard history", "closed", "clipboard history", delay=0.3)
        self.timed("the clipboard history closing", r, 120 * SLOW)

        # The sound popup (the tray's speaker), Escape.
        self.click_at(1165, bar_y)
        r = self.caught("sound popup", "opened", "sound popup", delay=0.45)
        self.timed("the sound popup opening", r, 170 * SLOW)
        time.sleep(0.5)
        self.keys("esc", wait=0)
        r = self.caught("sound popup", "closed", "sound popup", delay=0.3)
        self.timed("the sound popup closing", r, 120 * SLOW)

        # Animation effects off in Settings (back to the normal speed first).
        self.type_text("setting set motion.slowdown 1")
        self.keys("ret", wait=1)
        self.keys("meta_l", wait=1)
        self.type_text("settings")
        time.sleep(1)
        self.keys("ret")
        if not self.check(self.wait_serial(r"\[settings\] page home\n", 30), "Settings opens"):
            return
        time.sleep(2)
        self.qmp.keys("ctrl", "f")
        time.sleep(0.4)
        self.type_text("animation")
        time.sleep(0.8)
        self.keys("ret")
        self.check(self.wait_serial(r"\[settings\] page visual-effects\n", 10),
                   "searching \"animation\" opens Visual effects")
        time.sleep(1)
        self.keys("tab", "tab", "tab", "spc")   # back, crumb, the switch
        self.check(self.wait_serial(r"\[settings\] page visual-effects \(rebuilt\)", 10), "the switch turns them off")
        time.sleep(1)
        opened = self.count(r"\] window id=\d+ opened: starts")
        closed = self.count(r"\] window id=\d+ closed: starts")
        self.qmp.keys("meta_l", "f")
        self.check(self.wait_serial(r"title=File Browser\n", 20, 2), "Files opens again")
        time.sleep(2)
        self.keys("esc", wait=2)
        self.check(self.count(r"\] window id=\d+ opened: starts") == opened and
                   self.count(r"\] window id=\d+ closed: starts") == closed,
                   "and opens and closes without motion")
        self.check("User process crash" not in self.serial() and "Unknown Instruction" not in self.serial(),
                   "no program crashed")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--firmware", required=True)
    ap.add_argument("--code-name", default="edk2-x86_64-code.fd")
    ap.add_argument("--vars-name", default="edk2-i386-vars.fd")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--disk", required=True, help="an empty ext4 image")
    ap.add_argument("--out", required=True)
    ap.add_argument("--qmp-port", type=int, default=18457)
    ap.add_argument("--whpx", action="store_true")
    ap.add_argument("--gl", action="store_true")
    return Check(ap.parse_args()).run()


if __name__ == "__main__":
    sys.exit(main())
