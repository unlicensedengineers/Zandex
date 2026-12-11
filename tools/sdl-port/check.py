#!/usr/bin/env python3
"""SDL2 on Zandex, checked in QEMU (tools/run-sdl-check.sh).

Boots the desktop with a disk whose /autorun.sh starts /sdltest/sdl-check
(tools/sdl-port/sdl_check.c), then over QMP: the window's pixels in a
screendump (SDL's renderer drew blue with a yellow square), a click on the
square (SDL reports button 1 inside it and draws a green square), typed text
with and without Shift, an arrow key, the wheel, and Escape, which ends the
program. Its lines (SDLCHECK, SDLEV) come through the serial log.

  python3 check.py --iso ISO --disk DISK --out OUT_DIR
"""
import argparse
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "netsurf-suite"))
from drive import Qmp  # noqa: E402

BLUE = (0x2A, 0x7F, 0xD4)
YELLOW = (0xFF, 0xCC, 0x00)
GREEN = (0x22, 0xAA, 0x44)


class Screen:
    def __init__(self, path):
        with open(path, "rb") as f:
            data = f.read()
        parts = data.split(maxsplit=4)
        self.width, self.height = int(parts[1]), int(parts[2])
        self.pixels = parts[4][:self.width * self.height * 3]

    def box_of(self, rgb):
        needle = bytes(rgb)
        bx0, by0, bx1, by1 = self.width, self.height, -1, -1
        for y in range(self.height):
            row = self.pixels[y * self.width * 3:(y + 1) * self.width * 3]
            i = row.find(needle)
            first = last = -1
            while i != -1:
                if i % 3 == 0:
                    if first < 0:
                        first = i // 3
                    last = i // 3
                i = row.find(needle, i + 1)
            if first >= 0:
                bx0, bx1 = min(bx0, first), max(bx1, last)
                by0, by1 = min(by0, y), max(by1, y)
        return None if bx1 < 0 else (bx0, by0, bx1 + 1, by1 + 1)


class Check:
    name = "sdl-check"
    audiodev = "none,id=snd0"   # a subclass may record: "wav,id=snd0,path=..."
    memory = "3G"
    smp = "2"

    def __init__(self, args):
        self.args = args
        self.serial_path = os.path.join(args.out, "serial.log")
        self.passed = self.failed = 0
        self.shots = 0
        self.pointer = None

    def serial(self):
        try:
            with open(self.serial_path, "rb") as f:
                return f.read().decode("latin-1")
        except OSError:
            return ""

    def wait_serial(self, pattern, timeout):
        end = time.time() + timeout
        while time.time() < end:
            m = re.search(pattern, self.serial())
            if m:
                return m
            time.sleep(0.2)
        return None

    def check(self, ok, name, detail=""):
        print("[%s] %s: %s%s" % (self.name, "PASS" if ok else "FAIL", name, (" (%s)" % detail) if detail else ""),
              flush=True)
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        return ok

    def shot(self, name):
        self.shots += 1
        path = os.path.abspath(os.path.join(self.args.out, "shot-%02d-%s.ppm" % (self.shots, name)))
        self.qmp.cmd("screendump", filename=path)
        time.sleep(0.3)
        return Screen(path)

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

    def boot(self):
        a = self.args
        os.makedirs(a.out, exist_ok=True)
        qmp_path = os.path.join("/tmp", "sdl-check-%d.qmp" % os.getpid())
        vars_fd = os.path.join(a.out, "vars.fd")
        subprocess.run(["cp", a.vars_src, vars_fd], check=True)
        accel = ["-accel", "kvm", "-cpu", "host"] if os.access("/dev/kvm", os.W_OK) else ["-accel", "tcg", "-cpu", "max"]
        cmd = [a.qemu,
               "-drive", "if=pflash,format=raw,readonly=on,file=" + a.ovmf_code,
               "-drive", "if=pflash,format=raw,file=" + vars_fd,
               "-drive", "file=%s,media=cdrom" % a.iso,
               "-device", "ich9-ahci,id=ahci", "-drive", "id=d0,file=%s,if=none,format=raw" % a.disk,
               "-device", "ide-hd,drive=d0,bus=ahci.0",
               "-vga", "none", "-device", "virtio-vga", "-display", "none",
               "-device", "qemu-xhci,id=usb", "-device", "usb-kbd,bus=usb.0", "-device", "usb-mouse,bus=usb.0",
               "-audiodev", self.audiodev, "-device", "ich9-intel-hda", "-device", "hda-output,audiodev=snd0",
               "-fw_cfg", "name=opt/instantos/autologin,string=root",
               "-serial", "file:" + self.serial_path, "-qmp", "unix:%s,server,nowait" % qmp_path,
               "-m", self.memory, "-smp", self.smp, "-no-reboot"] + accel
        if os.path.exists(self.serial_path):
            os.remove(self.serial_path)
        self.proc = subprocess.Popen(cmd)
        for _ in range(100):
            if os.path.exists(qmp_path):
                break
            time.sleep(0.1)
        time.sleep(0.5)
        self.qmp = Qmp(qmp_path)
        # QMP's relative moves go to the USB mouse, the one the system reads.
        for m in self.qmp.cmd("query-mice"):
            if "USB" in m["name"] and not m["current"]:
                self.qmp.cmd("human-monitor-command", **{"command-line": "mouse_set %d" % m["index"]})

    def run(self):
        self.boot()
        try:
            self.body()
        finally:
            try:
                self.qmp.cmd("quit")
            except Exception:
                pass
            try:
                self.proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self.proc.kill()
        print("[%s] SCORE pass=%d fail=%d" % (self.name, self.passed, self.failed), flush=True)
        return 0 if self.failed == 0 and self.passed > 0 else 1

    def body(self):
        m = self.wait_serial(r"SDLCHECK video=(\S+) audio=(\S+)", 300)
        if not self.check(bool(m), "SDL starts with Zandex's drivers", m.group(0) if m else "no SDLCHECK line"):
            return
        self.check(m.group(1) == "zandex" and m.group(2) == "zandex", "video and audio drivers are zandex", m.group(0))
        d = self.wait_serial(r"SDLCHECK drawn renderer=(\S+)", 60)
        if not self.check(bool(d), "a window drawn with SDL's renderer", d.group(1) if d else ""):
            return
        time.sleep(2)
        s = self.shot("drawn")
        yellow, blue = s.box_of(YELLOW), s.box_of(BLUE)
        ok = yellow is not None and yellow[2] - yellow[0] == 100 and yellow[3] - yellow[1] == 100
        self.check(ok, "the yellow square is on screen, 100x100", str(yellow))
        self.check(blue is not None and blue[2] - blue[0] == 400 and blue[3] - blue[1] == 300,
                   "the blue window content is 400x300", str(blue))
        if not ok:
            return
        a = self.wait_serial(r"SDLCHECK audio (plays|stuck|open failed)[^\n]*", 20)
        self.check(bool(a) and a.group(1) == "plays", "sound plays through audio-manager",
                   a.group(0).strip() if a else "no audio line")

        cx, cy = (yellow[0] + yellow[2]) // 2, (yellow[1] + yellow[3]) // 2
        self.point(cx, cy)
        for down in (True, False):
            self.qmp.button(down)
            time.sleep(0.15)
        b = self.wait_serial(r"SDLEV button 1 down at (\d+),(\d+)", 10)
        self.check(bool(b) and abs(int(b.group(1)) - 100) <= 3 and abs(int(b.group(2)) - 100) <= 3,
                   "a click reaches SDL at the square's centre", b.group(0) if b else "")
        self.check(bool(self.wait_serial(r"SDLEV button 1 up", 5)), "the release too")
        time.sleep(1)
        s = self.shot("clicked")
        g = s.box_of(GREEN)
        self.check(g is not None and g[2] - g[0] == 100, "SDL drew the green square after the click", str(g))

        for q in ("h", "i"):
            self.qmp.keys(q)
            time.sleep(0.2)
        self.qmp.keys("shift", "a")
        time.sleep(0.2)
        self.qmp.keys("right")
        time.sleep(1)
        log = self.serial()
        self.check("SDLEV text h" in log and "SDLEV text i" in log, "typed letters arrive as text")
        self.check("SDLEV keydown H key=H" in log, "and as key events with SDL's names")
        self.check("SDLEV text A" in log, "Shift+A types A")
        self.check(re.search(r"SDLEV keydown Left Shift key=Left Shift mod=1", log) is not None,
                   "Shift is a key with its modifier")
        self.check("SDLEV keydown Right key=Right" in log and "SDLEV keyup Right" in log,
                   "an arrow key goes down and up, no text")
        self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": True, "button": "wheel-up"}}])
        self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": False, "button": "wheel-up"}}])
        w = self.wait_serial(r"SDLEV wheel (-?\d+)", 5)
        self.check(bool(w) and int(w.group(1)) > 0, "the wheel away from the user is positive", w.group(0) if w else "")

        self.qmp.keys("esc")
        self.check(bool(self.wait_serial(r"SDLCHECK bye", 15)), "Escape ends the program cleanly")
        time.sleep(2)
        crashes = self.serial().count("User process crash")
        self.check(crashes == 0, "no process crashed", "%d" % crashes)


def main_args():
    p = argparse.ArgumentParser()
    p.add_argument("--iso", required=True)
    p.add_argument("--disk", required=True)
    p.add_argument("--out", required=True)
    p.add_argument("--qemu", default="qemu-system-x86_64")
    p.add_argument("--ovmf-code", default="/usr/share/edk2/x64/OVMF_CODE.4m.fd")
    p.add_argument("--vars-src", default="/usr/share/edk2/x64/OVMF_VARS.4m.fd")
    return p.parse_args()


if __name__ == "__main__":
    sys.exit(Check(main_args()).run())
