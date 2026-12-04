#!/usr/bin/env python3
"""The start menu (plans/start-menu.md), checked in QEMU.

Boots the system image (build/iboot.iso) on an empty ext4 root disk and, over
QMP like a user: taps Super (the card is drawn above the taskbar's left end,
the start button pressed), Escape closes it; Ctrl+Esc opens it, typing "term"
searches and Enter starts the Terminal; in it a file is made under ~, which a
search for its name finds and Enter opens with Notepad; "> touch FILE" runs in
a new Terminal; the start button opens the menu, "All apps" shows the list, a
click elsewhere closes it; a pinned tile starts its app; the power button
opens the power menu and Shut down turns the machine off. Then it reads the
disk with debugfs (WSL's on Windows): the command ran.

  python check.py --qemu QEMU.exe --firmware DIR --iso ISO --disk EXT4.img --out OUT_DIR [--whpx]
"""
import argparse
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "netsurf-suite"))
from drive import Qmp  # noqa: E402

QCODES = {" ": ("spc",), "|": ("shift", "backslash"), ">": ("shift", "dot"), "/": ("slash",), ".": ("dot",),
          "-": ("minus",), "_": ("shift", "minus"), "&": ("shift", "7")}
COMPOSITOR = r"\[graphics\.compositor\] "

# Geometry (start.cpp, scene.cpp): the bar is 52 high, 12 from the edges.
CARD_W, CARD_H = 600, 620


def pixel(img, x, y):
    i = (y * img.width + x) * 3
    return tuple(img.pixels[i:i + 3])


def differing(a, b, box, tolerance=12):
    x0, y0, x1, y1 = box
    bad = total = 0
    for y in range(y0, y1, 2):
        for x in range(x0, x1, 2):
            total += 1
            if max(abs(p - q) for p, q in zip(pixel(a, x, y), pixel(b, x, y))) > tolerance:
                bad += 1
    return bad / max(1, total)


class Check:
    def __init__(self, args):
        self.args = args
        self.serial_path = os.path.join(args.out, "start.serial.log")
        self.passed = self.failed = 0
        self.shots = 0
        self.pointer = None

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
            time.sleep(0.2)
        return False

    def check(self, ok, name, detail=""):
        print("[start] %s: %s%s" % ("PASS" if ok else "FAIL", name, (" (%s)" % detail) if detail else ""), flush=True)
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        return ok

    def shot(self, name):
        self.shots += 1
        return self.qmp.screendump(os.path.abspath(os.path.join(self.args.out, "start-%02d-%s.ppm" % (self.shots, name))))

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

    def click(self):
        for down in (True, False):
            self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": down, "button": "left"}}])
            time.sleep(0.08)

    def click_at(self, x, y):
        self.point(x, y)
        self.click()
        time.sleep(0.8)

    def type_text(self, text):
        for ch in text:
            if ch.isalnum():
                keys = (ch.lower(),) if not ch.isupper() else ("shift", ch.lower())
            else:
                keys = QCODES[ch]
            self.qmp.keys(*keys)
            time.sleep(0.08)

    def run_line(self, text, wait=1.5):
        self.type_text(text)
        self.qmp.keys("ret")
        time.sleep(wait)

    def tap_super(self):
        self.qmp.keys("meta_l")
        time.sleep(1)

    def opened(self, n):
        return self.wait_serial(COMPOSITOR + r"start: opened, \d+ apps", 10, n)

    def closed(self, n):
        return self.wait_serial(COMPOSITOR + r"start: closed", 10, n)

    def wsl_path(self, path):
        m = re.match(r"([A-Za-z]):[\\/](.*)", path)
        return "/mnt/%s/%s" % (m.group(1).lower(), m.group(2).replace("\\", "/")) if os.name == "nt" and m else path

    def debugfs(self, command):
        base = ["wsl.exe", "-e", "/sbin/debugfs"] if os.name == "nt" else ["debugfs"]
        return subprocess.run(base + ["-R", command, self.wsl_path(os.path.abspath(self.args.disk))],
                              capture_output=True, text=True).stdout

    def run(self):
        a = self.args
        os.makedirs(a.out, exist_ok=True)
        open(self.serial_path, "wb").close()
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
               "-m", "2G", "-smp", "2", "-display", "none", "-monitor", "none",
               "-qmp", "%s,server=on,wait=off" % qmp_addr,
               "-fw_cfg", "name=opt/instantos/autologin,string=root",   # signs in at once (no greeter)
               "-serial", "file:%s" % self.serial_path, "-no-reboot"]
        cmd += ["-accel", "whpx,kernel-irqchip=off"] if a.whpx else ["-accel", "kvm", "-cpu", "max,+tsc"]
        qemu = subprocess.Popen(cmd)
        powered_off = False
        try:
            self.qmp = Qmp(qmp_addr)
            self.check(self.wait_serial(COMPOSITOR + r"ready", 180), "the desktop is up")
            time.sleep(3)
            self.drive()
            try:
                qemu.wait(30)
                powered_off = True
            except Exception:
                pass
            self.check(powered_off, "Shut down turns the machine off")
        finally:
            if not powered_off:
                try:
                    self.qmp.cmd("quit")
                except Exception:
                    pass
                try:
                    qemu.wait(15)
                except Exception:
                    qemu.kill()
        self.files()
        print("[start] SCORE pass=%d fail=%d" % (self.passed, self.failed), flush=True)
        return 0 if self.failed == 0 else 1

    def drive(self):
        before = self.shot("desktop")
        w, h = before.width, before.height
        bar_y = h - 12 - 52
        card = (12, bar_y - 12 - min(CARD_H, bar_y - 24), 12 + min(CARD_W, w - 24), bar_y - 12)
        inner = (card[0] + 8, card[1] + 8, card[2] - 8, card[3] - 8)
        start_button = (12 + 8 + 18, bar_y + 8 + 18)

        # A tap of Super opens it, Escape closes it.
        self.tap_super()
        self.check(self.opened(1), "a tap of Super opens the start menu")
        time.sleep(1)
        menu = self.shot("open")
        frac = differing(before, menu, inner)
        self.check(frac > 0.5, "the card is drawn above the taskbar's left end", "%.0f%% of it changed" % (100 * frac))
        self.check(differing(before, menu, (start_button[0] - 14, start_button[1] - 14, start_button[0] + 14,
                                            start_button[1] + 14)) > 0.1, "the start button shows it pressed")
        self.qmp.keys("esc")
        self.check(self.closed(1), "Escape closes it")
        time.sleep(1)
        frac = differing(before, self.shot("closed"), inner)
        self.check(frac < 0.02, "and the desktop is back", "%.0f%% still differs" % (100 * frac))

        # Ctrl+Esc, a search for the terminal, Enter.
        self.qmp.keys("ctrl", "esc")
        self.check(self.opened(2), "Ctrl+Esc opens it")
        time.sleep(0.5)
        self.type_text("term")
        time.sleep(1)
        self.shot("search-term")
        self.qmp.keys("ret")
        self.check(self.wait_serial(COMPOSITOR + r"start: launched Terminal", 10), "typing \"term\" and Enter starts the Terminal")
        self.check(self.wait_serial(r"title=Terminal", 30), "its window opens")
        time.sleep(4)
        self.run_line("mkdir -p /root/docs && echo hello > /root/docs/quarterly-plan.txt && sync", 2)

        # A file under ~ found by its name and opened with Notepad.
        self.tap_super()
        self.check(self.opened(3), "Super again")
        self.type_text("quarterly")
        time.sleep(1.5)
        self.shot("search-file")
        self.qmp.keys("ret")
        self.check(self.wait_serial(COMPOSITOR + r"start: opening /root/docs/quarterly-plan\.txt with Notepad", 10),
                   "a file under ~ is found by name and Enter opens it with Notepad")
        self.check(self.wait_serial(r"title=Notepad", 30), "Notepad's window opens")
        time.sleep(2)

        # A command, run in a new Terminal.
        self.tap_super()
        self.check(self.opened(4), "Super once more")
        self.type_text("> touch /root/from-start")
        time.sleep(1)
        self.shot("command")
        self.qmp.keys("ret")
        self.check(self.wait_serial(COMPOSITOR + r"start: running a command in Terminal", 10),
                   "\"> command\" and Enter run it in a Terminal")
        self.check(self.wait_serial(r"title=Terminal", 30, 2), "a second Terminal opens")
        time.sleep(3)

        # The start button, All apps, a click elsewhere.
        self.click_at(*start_button)
        self.check(self.opened(5), "the start button opens it")
        main_view = self.shot("button")
        cx, cy = card[0], card[1]
        self.click_at(cx + CARD_W - 120 + 48, cy + 82 + 14)
        time.sleep(0.5)
        all_apps = self.shot("all-apps")
        frac = differing(main_view, all_apps, (cx + 24, cy + 120, cx + CARD_W - 24, cy + 400))
        self.check(frac > 0.1, "\"All apps\" shows the list", "%.0f%% of the content changed" % (100 * frac))
        self.click_at(w - 200, 200)
        self.check(self.closed(5), "a click elsewhere closes it")

        # A pinned tile (the first: Terminal).
        launched = self.count(COMPOSITOR + r"start: launched Terminal")
        self.click_at(*start_button)
        self.check(self.opened(6), "the start button again")
        self.click_at(cx + 24 + 69, cy + 120 + 34)
        self.check(self.wait_serial(COMPOSITOR + r"start: launched Terminal", 10, launched + 1),
                   "a click on a pinned tile starts its app")
        time.sleep(3)

        # The power menu: Shut down.
        self.click_at(*start_button)
        self.check(self.opened(7), "and again")
        power = (cx + CARD_W - 60 + 18, card[3] - 50 + 18)
        self.click_at(*power)
        self.shot("power")
        try:
            # The machine may be off before the release is sent.
            self.click_at(cx + CARD_W - 244 + 6 + 40, card[3] - 64 - 8 - 132 + 6 + 2 * 40 + 20)
        except OSError:
            pass
        self.check(self.wait_serial(COMPOSITOR + r"start: shut down", 10), "the power menu's Shut down")

    def files(self):
        listing = self.debugfs("ls -l /root")
        self.check("from-start" in listing, "the command ran (/root/from-start)", listing.strip()[-200:])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--firmware", required=True)
    ap.add_argument("--code-name", default="edk2-x86_64-code.fd")
    ap.add_argument("--vars-name", default="edk2-i386-vars.fd")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--disk", required=True, help="an empty ext4 image")
    ap.add_argument("--out", required=True)
    ap.add_argument("--qmp-port", type=int, default=18452)
    ap.add_argument("--whpx", action="store_true")
    return Check(ap.parse_args()).run()


if __name__ == "__main__":
    sys.exit(main())
