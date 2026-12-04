#!/usr/bin/env python3
"""The system clipboard and its history (Super+V), checked in QEMU.

Boots the system image (build/iboot.iso) on an empty ext4 root disk, opens the
terminal and, over QMP like a user: copies a line of text with `clip`, takes a
screenshot with PrintScreen (it goes on the clipboard too), opens the history
with Super+V (two entries, the card drawn), chooses the text with Down and
Enter (it goes on top and the terminal gets Ctrl+V, which pastes it, so the
shell runs it), forgets the screenshot with Super+V, Delete and Escape, and
saves what `clip` reads back. Then it reads the disk with debugfs (WSL's on
Windows): the pasted command ran, the text and the screenshot came back from
the clipboard byte for byte (the PNG the same as the one in ~/Pictures), and
the history listings say what they should.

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
          "-": ("minus",), "_": ("shift", "minus")}
TEXT = "touch /root/pasted-ok"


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
        self.serial_path = os.path.join(args.out, "clipboard.serial.log")
        self.passed = self.failed = 0
        self.shots = 0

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
        print("[clipboard] %s: %s%s" % ("PASS" if ok else "FAIL", name, (" (%s)" % detail) if detail else ""),
              flush=True)
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        return ok

    def shot(self, name):
        self.shots += 1
        return self.qmp.screendump(os.path.abspath(os.path.join(self.args.out, "clip-%02d-%s.ppm" % (self.shots, name))))

    def steps(self, dx, dy):
        while dx or dy:
            sx = max(-40, min(40, dx))
            sy = max(-40, min(40, dy))
            self.qmp.move(sx, sy)
            dx -= sx
            dy -= sy
            time.sleep(0.05)

    def point(self, x, y):
        if getattr(self, "pointer", None) is None:
            self.steps(-4000, -4000)
            time.sleep(0.3)
            self.pointer = (0, 0)
        self.steps(x - self.pointer[0], y - self.pointer[1])
        self.pointer = (x, y)
        time.sleep(0.3)

    def click(self, times=1):
        for _ in range(times):
            for down in (True, False):
                self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": down, "button": "left"}}])
                time.sleep(0.05)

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

    def wsl_path(self, path):
        m = re.match(r"([A-Za-z]):[\\/](.*)", path)
        return "/mnt/%s/%s" % (m.group(1).lower(), m.group(2).replace("\\", "/")) if os.name == "nt" and m else path

    def debugfs(self, command):
        base = ["wsl.exe", "-e", "/sbin/debugfs"] if os.name == "nt" else ["debugfs"]
        return subprocess.run(base + ["-R", command, self.wsl_path(os.path.abspath(self.args.disk))],
                              capture_output=True, text=True).stdout

    def read_file(self, path):
        out = os.path.abspath(os.path.join(self.args.out, "disk-" + os.path.basename(path)))
        if os.path.exists(out):
            os.remove(out)
        self.debugfs('dump "%s" "%s"' % (path, self.wsl_path(out)))
        try:
            with open(out, "rb") as f:
                return f.read()
        except OSError:
            return None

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
        try:
            self.qmp = Qmp(qmp_addr)
            self.check(self.wait_serial(r"\[graphics\.compositor\] ready", 180), "the desktop is up")
            time.sleep(3)
            self.drive()
            time.sleep(4)   # ext4 commits within a second; StorageSync too
        finally:
            try:
                self.qmp.cmd("quit")
            except Exception:
                pass
            try:
                qemu.wait(15)
            except Exception:
                qemu.kill()
        self.files()
        print("[clipboard] SCORE pass=%d fail=%d" % (self.passed, self.failed), flush=True)
        return 0 if self.failed == 0 else 1

    def drive(self):
        self.qmp.keys("meta_l", "t")
        self.check(self.wait_serial(r"title=Terminal", 30), "the terminal opens")
        time.sleep(4)
        self.run_line("echo %s | clip" % TEXT)

        self.qmp.keys("print")
        self.check(self.wait_serial(r"screenshot copied to the clipboard", 30), "PrintScreen puts the screenshot on the clipboard")
        self.check(self.wait_serial(r"screenshot saved: \S+\.png", 30), "and saves it")
        time.sleep(1)

        before = self.shot("before")
        w, h = before.width, before.height
        self.qmp.keys("meta_l", "v")
        self.check(self.wait_serial(r"clipboard history: 2 entries", 10), "Super+V opens the history: two entries")
        time.sleep(1.5)
        card = self.shot("history")
        box = (w // 2 - 190, h - 64 - 2 * 64 - 60, w // 2 + 190, h - 70)
        self.check(differing(before, card, box) > 0.2, "the card is drawn above the taskbar",
                   "%.0f%% of its area changed" % (100 * differing(before, card, box)))
        self.qmp.keys("down")
        time.sleep(0.5)
        self.qmp.keys("ret")
        self.check(self.wait_serial(r"clipboard: pasted into window id=", 10), "Enter pastes the second entry into the terminal")
        time.sleep(1)
        self.qmp.keys("ret")   # the pasted line ran already (its newline); an empty line is harmless
        time.sleep(1.5)
        after = self.shot("closed")
        frac = differing(card, after, box)
        self.check(frac > 0.2 and differing(before, after, (box[0], h - 130, box[2], h - 70)) < 0.05,
                   "the card closed", "%.0f%% of its area changed back" % (100 * frac))

        self.run_line("clip -l > /root/list1.txt")
        self.run_line("clip -o > /root/text.txt")
        self.run_line("clip -o -n 2 -t image/png > /root/shot.png", 3)

        # Forget the screenshot (now the second entry): Super+V, Down, Delete, Escape.
        self.qmp.keys("meta_l", "v")
        self.check(self.wait_serial(r"clipboard history: 2 entries", 10, 2), "Super+V again")
        time.sleep(1)
        self.qmp.keys("down")
        time.sleep(0.3)
        self.qmp.keys("delete")
        time.sleep(0.5)
        self.qmp.keys("esc")
        time.sleep(1)
        self.run_line("clip -l > /root/list2.txt")

        # The terminal's own copy: a triple click selects the first line (the
        # `echo ... | clip` command), Ctrl+Shift+C copies it.
        m = re.search(r"window id=\d+ x=(\d+) y=(\d+) w=\d+ h=\d+ title=Terminal", self.serial())
        if self.check(m is not None, "the terminal's place is known"):
            x, y = int(m.group(1)), int(m.group(2))
            # Content: kBorder right of x, 40 below y; 12 px padding, rows of the font's height.
            self.point(x + 1 + 12 + 40, y + 40 + 12 + 7)
            self.click(3)
            time.sleep(0.5)
            self.qmp.keys("ctrl", "shift", "c")
            time.sleep(0.5)
            self.run_line("clip -o > /root/selected.txt")
        self.run_line("sync", 2)

    def files(self):
        listing = self.debugfs("ls -l /root")
        self.check("pasted-ok" in listing, "the pasted command ran (/root/pasted-ok)", listing.strip()[-200:])
        text = self.read_file("/root/text.txt")
        self.check(text == (TEXT + "\n").encode(), "clip -o gives the text back", repr(text))
        shot = self.read_file("/root/shot.png")
        pictures = self.debugfs("ls /root/Pictures")
        names = re.findall(r"screenshot_[\d_-]+\.png", pictures)
        saved = self.read_file("/root/Pictures/" + names[0]) if names else None
        self.check(shot is not None and shot[:8] == b"\x89PNG\r\n\x1a\n" and shot == saved,
                   "the screenshot comes back from the clipboard as the PNG in ~/Pictures",
                   "%s bytes vs %s" % (len(shot) if shot else None, len(saved) if saved else None))
        list1 = (self.read_file("/root/list1.txt") or b"").decode("latin-1")
        lines = [l for l in list1.splitlines() if l.strip()]
        self.check(len(lines) == 2 and "text/plain" in lines[0] and TEXT in lines[0] and "image/png" in lines[1],
                   "the history after the paste: the text on top, the screenshot below", repr(list1))
        list2 = (self.read_file("/root/list2.txt") or b"").decode("latin-1")
        lines = [l for l in list2.splitlines() if l.strip()]
        self.check(len(lines) == 1 and "text/plain" in lines[0], "Delete in the history forgot the screenshot", repr(list2))
        selected = (self.read_file("/root/selected.txt") or b"").decode("latin-1")
        line = selected.rstrip("\n")
        self.check(line.endswith("echo %s | clip" % TEXT) and "\n" not in line,
                   "a triple click and Ctrl+Shift+C copy the terminal's line", repr(selected))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--firmware", required=True)
    ap.add_argument("--code-name", default="edk2-x86_64-code.fd")
    ap.add_argument("--vars-name", default="edk2-i386-vars.fd")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--disk", required=True, help="an empty ext4 image")
    ap.add_argument("--out", required=True)
    ap.add_argument("--qmp-port", type=int, default=18451)
    ap.add_argument("--whpx", action="store_true")
    return Check(ap.parse_args()).run()


if __name__ == "__main__":
    sys.exit(main())
