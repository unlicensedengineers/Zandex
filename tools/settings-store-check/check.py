#!/usr/bin/env python3
"""The settings store (settings-manager, <instantos/settings.h>), checked
across a restart in QEMU.

Boots the system image (build/iboot.iso) twice on the same ext4 root disk,
with an HDA codec. First boot, like a user: the volume to 37 % (audioctl),
a setting by hand (`setting set`), a file opened in Notepad (Recent), a
wallpaper picked in Settings › Background, Cube unpinned from the start
menu with a right click. Second boot: audio-manager restores 37 %, the
compositor the wallpaper, the start menu shows the file under Recent and no
Cube, and `setting get` gives the value back. Then /config/settings.conf is
read off the disk with debugfs.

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

QCODES = {" ": ("spc",), ".": ("dot",), "/": ("slash",), "-": ("minus",), ",": ("comma",), ">": ("shift", "dot"),
          "&": ("shift", "7"), "_": ("shift", "minus")}


class Check:
    def __init__(self, args):
        self.args = args
        self.passed = self.failed = 0
        self.pointer = None
        self.serial_path = None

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
        print("[store] %s: %s%s" % ("PASS" if ok else "FAIL", name, (" (%s)" % detail) if detail else ""), flush=True)
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        return ok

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

    def click_at(self, x, y, button="left"):
        self.point(x, y)
        for down in (True, False):
            self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": down, "button": button}}])
            time.sleep(0.08)
        time.sleep(0.8)

    def type_text(self, text):
        for ch in text:
            keys = (ch.lower(),) if ch.isalnum() and not ch.isupper() else ("shift", ch.lower()) if ch.isalpha() else \
                (ch,) if ch.isdigit() else QCODES[ch]
            self.qmp.keys(*keys)
            time.sleep(0.07)

    def run_line(self, text, wait=1.5):
        self.type_text(text)
        self.qmp.keys("ret")
        time.sleep(wait)

    def keys(self, *names, wait=0.4):
        for name in names:
            self.qmp.keys(name)
            time.sleep(wait)

    def wsl_path(self, path):
        m = re.match(r"([A-Za-z]):[\\/](.*)", path)
        return "/mnt/%s/%s" % (m.group(1).lower(), m.group(2).replace("\\", "/")) if os.name == "nt" and m else path

    def debugfs(self, command):
        base = ["wsl.exe", "-e", "/sbin/debugfs"] if os.name == "nt" else ["debugfs"]
        return subprocess.run(base + ["-R", command, self.wsl_path(os.path.abspath(self.args.disk))],
                              capture_output=True, text=True).stdout

    def boot(self, name, drive):
        a = self.args
        self.serial_path = os.path.join(a.out, "store-%s.serial.log" % name)
        self.pointer = None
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
               "-audiodev", "none,id=snd0", "-device", "ich9-intel-hda", "-device", "hda-output,audiodev=snd0",
               "-m", "2G", "-smp", "2", "-display", "none", "-monitor", "none",
               "-qmp", "%s,server=on,wait=off" % qmp_addr,
               "-fw_cfg", "name=opt/instantos/autologin,string=root",   # signs in at once (no greeter)
               "-serial", "file:%s" % self.serial_path, "-no-reboot"]
        cmd += ["-accel", "whpx,kernel-irqchip=off"] if a.whpx else ["-accel", "kvm", "-cpu", "max,+tsc"]
        qemu = subprocess.Popen(cmd)
        try:
            self.qmp = Qmp(qmp_addr)
            self.check(self.wait_serial(r"\[graphics\.compositor\] ready", 180), "%s: the desktop is up" % name)
            time.sleep(3)
            drive()
        finally:
            try:
                self.qmp.cmd("quit")
            except Exception:
                pass
            try:
                qemu.wait(15)
            except Exception:
                qemu.kill()

    def start_card(self):
        # (start.cpp) 600 x 620 above the bar's left end; the screen 1280 x 720.
        w, h = 1280, 720
        bar_y = h - 12 - 52
        height = min(620, bar_y - 24)
        return 12, bar_y - 12 - height

    def first(self):
        self.check(self.wait_serial(r"\[settings-manager\] ready: \d+ settings, kept on the disk", 30),
                   "first boot: settings-manager keeps them on the disk")
        self.qmp.keys("meta_l", "t")
        self.check(self.wait_serial(r"title=Terminal", 30), "the terminal opens")
        time.sleep(4)
        self.run_line("audioctl volume 37")
        self.check(self.wait_serial(r"master 37%", 10), "audioctl sets the volume to 37%")
        self.run_line("setting set test.greeting hello world")
        self.run_line("mkdir -p /root/docs && echo hi > /root/docs/plan.txt")
        self.run_line("/Apps/Notepad/notepad.app /root/docs/plan.txt &", 4)
        self.check(self.wait_serial(r"title=Notepad", 20), "Notepad opens the file")
        # Settings › Background: Tab to the second picture (the breadcrumb,
        # the theme's, then the first picture), Enter.
        self.keys("meta_l", wait=1)
        self.type_text("settings")
        time.sleep(1)
        self.keys("ret")
        self.wait_serial(r"\[settings\] page home", 20)
        time.sleep(2)
        self.qmp.keys("ctrl", "f")
        time.sleep(0.4)
        self.type_text("background")
        time.sleep(0.8)
        self.keys("ret")
        self.check(self.wait_serial(r"\[settings\] page background\n", 10), "Settings opens Background")
        time.sleep(1.5)
        self.keys("tab", "tab", "tab", "tab", "ret")
        self.check(self.wait_serial(r"\[settings\] page background \(rebuilt\)", 10), "a picture is chosen")
        self.keys("ctrl", "w")
        time.sleep(1)
        # The start menu: right-click Cube (the seventh pin), Unpin.
        self.keys("meta_l", wait=1)
        self.check(self.wait_serial(r"start: opened", 10), "the start menu opens")
        cx, cy = self.start_card()
        i = 6
        x, y = cx + 24 + (i % 4) * 138 + 69, cy + 120 + (i // 4) * 96 + 34
        self.click_at(x, y, "right")
        self.click_at(x + 30, y + 26)
        self.check(self.wait_serial(r"start: unpinned Cube", 10), "a right click unpins Cube")
        self.keys("esc", wait=1)
        self.run_line("sync", 4)   # settings-manager writes half a second after the last change

    def second(self):
        self.check(self.wait_serial(r"\[settings-manager\] ready: \d+ settings, kept on the disk", 30),
                   "second boot: settings-manager read them back")
        m = re.search(r"read (\d+) settings", self.serial())
        self.check(m is not None and int(m.group(1)) >= 6, "with at least six settings", m.group(0) if m else "none")
        self.check(self.wait_serial(r"restored: master 37%", 10), "audio-manager restores the volume (37%)",
                   (re.findall(r"restored: [^\n]*", self.serial()) or ["no line"])[0])
        m = re.search(r"wallpaper: restored (\S+)", self.serial())
        self.check(m is not None and m.group(1).endswith(".png"), "the compositor restores the wallpaper",
                   m.group(1) if m else "not restored")
        self.keys("meta_l", wait=1.5)
        line = re.search(r"start: opened, \d+ apps, (\d+) recent, pinned:([^\n]*)", self.serial())
        self.check(line is not None and int(line.group(1)) >= 1, "the start menu shows the file under Recent",
                   line.group(0) if line else "no line")
        self.check(line is not None and "Cube" not in line.group(2) and "Terminal" in line.group(2),
                   "and Cube is still unpinned", line.group(2).strip() if line else "")
        self.keys("esc", wait=1)
        self.qmp.keys("meta_l", "t")
        self.wait_serial(r"title=Terminal", 30)
        time.sleep(4)
        self.run_line("setting get test.greeting > /root/greeting.txt")
        self.run_line("setting where > /root/where.txt")
        self.run_line("sync", 3)

    def run(self):
        os.makedirs(self.args.out, exist_ok=True)
        self.boot("first", self.first)
        time.sleep(2)
        self.boot("second", self.second)
        conf = self.debugfs("cat /config/settings.conf")
        for key in ("sound.volume=37", "test.greeting=hello world", "recent.files.0=/root/docs/plan.txt",
                    "desktop.wallpaper=/System/Assets/backgrounds/", "start.pins="):
            self.check(key in conf, "/config/settings.conf has " + key)
        self.check("Cube" not in (re.search(r"start\.pins=([^\n]*)", conf) or [None, ""])[1] if conf else False,
                   "start.pins has no Cube")
        greeting = self.debugfs("cat /root/greeting.txt").strip()
        self.check(greeting == "hello world", "`setting get` gives the value back", repr(greeting))
        where = self.debugfs("cat /root/where.txt").strip()
        self.check(where == "/config/settings.conf", "`setting where` names the file", repr(where))
        print("[store] SCORE pass=%d fail=%d" % (self.passed, self.failed), flush=True)
        return 0 if self.failed == 0 else 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--firmware", required=True)
    ap.add_argument("--code-name", default="edk2-x86_64-code.fd")
    ap.add_argument("--vars-name", default="edk2-i386-vars.fd")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--disk", required=True, help="an empty ext4 image")
    ap.add_argument("--out", required=True)
    ap.add_argument("--qmp-port", type=int, default=18454)
    ap.add_argument("--whpx", action="store_true")
    return Check(ap.parse_args()).run()


if __name__ == "__main__":
    sys.exit(main())
