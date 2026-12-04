#!/usr/bin/env python3
"""Fullscreen windows, checked in QEMU.

Boots the system image (build/iboot.iso, live: no disk), opens the file
browser and presses F11 over QMP: the window must then cover the whole screen
without its frame (the top corners show the window's colour, not the
wallpaper), the taskbar must be gone, a click must reach the window at the
screen's edge, and a second F11 must bring the screen back as it was (the
window where it was, the taskbar there). Screendumps go to --out.

  python check.py --qemu QEMU.exe --firmware DIR --iso ISO --out OUT_DIR [--whpx] [--gl --disk EXT4.img]

`--gl` writes `gl` to /display.cfg on the ext4 disk given (the GL backend on
Mesa's softpipe, as the PC draws; debugfs, WSL's on Windows) and waits longer.
"""
import argparse
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "netsurf-suite"))
from drive import Image, Qmp  # noqa: E402


def pixel(img, x, y):
    i = (y * img.width + x) * 3
    return tuple(img.pixels[i:i + 3])


def dark(img, box):
    x0, y0, x1, y1 = box
    return sum(1 for y in range(y0, y1) for x in range(x0, x1) if sum(pixel(img, x, y)) < 300)


def differing(a, b, box, skip=None, tolerance=12):
    """Fraction of the box's pixels (every other one) that differ between two screendumps."""
    x0, y0, x1, y1 = box
    bad = total = 0
    for y in range(y0, y1, 2):
        for x in range(x0, x1, 2):
            if skip and skip[0] <= x < skip[2] and skip[1] <= y < skip[3]:
                continue
            total += 1
            if max(abs(p - q) for p, q in zip(pixel(a, x, y), pixel(b, x, y))) > tolerance:
                bad += 1
    return bad / max(1, total)


class Check:
    def __init__(self, args):
        self.args = args
        self.serial_path = os.path.join(args.out, "fullscreen.serial.log")
        self.passed = self.failed = 0
        self.shots = 0
        self.pointer = None

    def serial(self):
        try:
            with open(self.serial_path, "rb") as f:
                return f.read().decode("latin-1")
        except OSError:
            return ""

    def wait_serial(self, pattern, timeout, count=1):
        end = time.time() + timeout
        while time.time() < end:
            if len(re.findall(pattern, self.serial())) >= count:
                return True
            time.sleep(0.2)
        return False

    def check(self, ok, name, detail=""):
        print("[fullscreen] %s: %s%s" % ("PASS" if ok else "FAIL", name, (" (%s)" % detail) if detail else ""),
              flush=True)
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        return ok

    def shot(self, name):
        self.shots += 1
        path = os.path.abspath(os.path.join(self.args.out, "fs-%02d-%s.ppm" % (self.shots, name)))
        return self.qmp.screendump(path)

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

    def wsl_path(self, path):
        m = re.match(r"([A-Za-z]):[\\/](.*)", path)
        return "/mnt/%s/%s" % (m.group(1).lower(), m.group(2).replace("\\", "/")) if os.name == "nt" and m else path

    def run(self):
        a = self.args
        os.makedirs(a.out, exist_ok=True)
        open(self.serial_path, "wb").close()
        self.slow = 6 if a.gl else 1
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
               ] + (["-drive", "id=disk0,file=%s,if=none,format=raw" % os.path.abspath(a.disk),
                     "-device", "ich9-ahci,id=ahci", "-device", "ide-hd,drive=disk0,bus=ahci.0"] if a.disk else []) + [
               "-device", "qemu-xhci,id=usb", "-device", "usb-kbd,bus=usb.0", "-device", "usb-mouse,bus=usb.0",
               "-m", "2G", "-smp", "2", "-display", "none", "-monitor", "none",
               "-qmp", "%s,server=on,wait=off" % qmp_addr,
               "-fw_cfg", "name=opt/instantos/autologin,string=root",   # signs in at once (no greeter)
               "-serial", "file:%s" % self.serial_path, "-no-reboot"]
        cmd += ["-accel", "whpx,kernel-irqchip=off"] if a.whpx else ["-accel", "kvm", "-cpu", "max,+tsc"]
        qemu = subprocess.Popen(cmd)
        try:
            self.qmp = Qmp(qmp_addr)
            for m in self.qmp.cmd("query-mice"):
                if "USB" in m["name"] and not m["current"]:
                    self.qmp.cmd("human-monitor-command", **{"command-line": "mouse_set %d" % m["index"]})
            self.check(self.wait_serial(r"\[graphics\.compositor\] ready", 180), "the desktop is up")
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
        print("[fullscreen] SCORE pass=%d fail=%d" % (self.passed, self.failed), flush=True)
        return 0 if self.failed == 0 else 1

    def drive(self):
        self.qmp.keys("meta_l", "f")
        self.check(self.wait_serial(r"title=File Browser", 30), "the file browser opens")
        m = re.search(r"window id=(\d+) x=(\d+) y=(\d+) w=(\d+) h=(\d+) title=File Browser", self.serial())
        time.sleep(2 * self.slow)
        desk = self.shot("desktop")
        w, h = desk.width, desk.height
        # Park the pointer in the middle, where the window is in both states.
        self.point(w // 2, h // 2)
        time.sleep(1 * self.slow)
        desk = self.shot("windowed")
        bar = (w // 2 - 200, h - 60, w // 2 + 200, h - 16)   # the pinned tiles

        self.qmp.keys("f11")
        self.check(self.wait_serial(r"fullscreen window id=", 15), "F11 asks for fullscreen and the compositor does it")
        time.sleep(1.5 * self.slow)
        full = self.shot("fullscreen")
        # The tiles' icons are dark on a light bar; the list there is white.
        icons_before, icons_after = dark(desk, bar), dark(full, bar)
        self.check(icons_before > 50 and icons_after == 0, "the taskbar is gone",
                   "dark icon pixels where the tiles were: %d -> %d" % (icons_before, icons_after))
        corners = [pixel(full, 2, 2), pixel(full, w - 3, 2), pixel(full, 2, h - 3), pixel(full, w - 3, h - 3)]
        wall = [pixel(desk, 2, 2), pixel(desk, w - 3, 2)]
        self.check(all(c != wall[0] and c != wall[1] for c in corners[:2]),
                   "the window reaches the top corners (no wallpaper there)", "%s vs wallpaper %s" % (corners, wall))
        if m:
            x, y = int(m.group(2)), int(m.group(3))
            # Where the window's title bar was is the window's content now,
            # not the frame's title text.
            self.check(differing(desk, full, (x + 60, y + 4, x + 300, y + 36)) > 0.05,
                       "the title bar is gone")
        # A click at the screen's bottom edge reaches the window (no taskbar
        # takes it): the file browser's status line or list, nothing in the log
        # about the taskbar starting an app.
        launches = len(re.findall(r"window id=", self.serial()))
        self.point(w // 2, h - 4)
        self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": True, "button": "left"}}])
        time.sleep(0.2)
        self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": False, "button": "left"}}])
        time.sleep(2 * self.slow)
        self.check(len(re.findall(r"window id=", self.serial())) == launches,
                   "a click where the taskbar was does not start an app")
        self.point(w // 2, h // 2)

        self.qmp.keys("f11")
        self.check(self.wait_serial(r"windowed again id=", 15), "F11 again leaves fullscreen")
        time.sleep(1.5 * self.slow)
        back = self.shot("windowed-again")
        clock = (w - 260, h - 70, w, h)
        frac = differing(desk, back, (0, 0, w, h), skip=clock)
        self.check(frac < 0.02, "the screen is as it was (window, frame, taskbar)", "%.1f%% differs" % (100 * frac))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--firmware", required=True)
    ap.add_argument("--code-name", default="edk2-x86_64-code.fd")
    ap.add_argument("--vars-name", default="edk2-i386-vars.fd")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--qmp-port", type=int, default=18441)
    ap.add_argument("--whpx", action="store_true")
    ap.add_argument("--gl", action="store_true")
    ap.add_argument("--disk", help="an ext4 image (--gl writes /display.cfg there)")
    args = ap.parse_args()
    if args.gl and not args.disk:
        ap.error("--gl needs --disk")
    return Check(args).run()


if __name__ == "__main__":
    sys.exit(main())
