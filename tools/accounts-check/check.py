#!/usr/bin/env python3
"""Accounts, sign-in and lock (Figma "Sign-in & accounts"), checked in QEMU.

1. An empty ext4 root (an installed system without accounts): the first
   start asks for an account; it is made by keyboard (Maya Chen, maya, a
   password) and signs in. A terminal runs as maya (whoami, HOME). Super+L
   locks; a key shows the sign-in; a wrong password is refused; the right one
   signs in again.
2. The same disk again: the lock screen, then the password signs maya in;
   /config/users.db and /Users/maya are on the disk.
3. The live image (no disk): the lock screen, then Live's Sign in button.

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

QCODES = {" ": ("spc",), ".": ("dot",), "/": ("slash",), "-": ("minus",), ">": ("shift", "dot"), "$": ("shift", "4"),
          ";": ("semicolon",), "_": ("shift", "minus")}
PASSWORD = "Aster2026"
ROOT_PASSWORD = "Rootkey77"


class Check:
    def __init__(self, args):
        self.args = args
        self.passed = self.failed = 0
        self.serial_path = None
        self.shots = 0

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
        print("[accounts] %s: %s%s" % ("PASS" if ok else "FAIL", name, (" (%s)" % detail) if detail else ""), flush=True)
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        return ok

    def shot(self, name):
        self.shots += 1
        return self.qmp.screendump(os.path.abspath(os.path.join(self.args.out, "accounts-%02d-%s.ppm" % (self.shots, name))))

    def type_text(self, text):
        for ch in text:
            if ch.isalpha():
                keys = ("shift", ch.lower()) if ch.isupper() else (ch,)
            elif ch.isdigit():
                keys = (ch,)
            else:
                keys = QCODES[ch]
            self.qmp.keys(*keys)
            time.sleep(0.07)

    def key(self, *names, wait=0.4):
        for n in names:
            self.qmp.keys(n)
            time.sleep(wait)

    def run_line(self, text, wait=1.5):
        self.type_text(text)
        self.qmp.keys("ret")
        time.sleep(wait)

    def steps(self, dx, dy):
        while dx or dy:
            sx = max(-40, min(40, dx))
            sy = max(-40, min(40, dy))
            self.qmp.move(sx, sy)
            dx -= sx
            dy -= sy
            time.sleep(0.05)

    def click_at(self, x, y):
        if getattr(self, "pointer", None) is None:
            self.steps(-4000, -4000)
            time.sleep(0.3)
            self.pointer = (0, 0)
        self.steps(x - self.pointer[0], y - self.pointer[1])
        self.pointer = (x, y)
        time.sleep(0.3)
        for down in (True, False):
            self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": down, "button": "left"}}])
            time.sleep(0.08)
        time.sleep(0.8)

    # The start menu's account menu (start.cpp; a 1280 x 720 screen): the
    # card's bottom is 644, the account card at (138, 612), the menu's four
    # items (Account settings, Lock, Switch user, Sign out) from y 406.
    def account_menu(self, item):
        self.key("meta_l", wait=1)
        self.click_at(138, 612)
        self.click_at(148, 406 + item * 40 + 20)

    def wsl_path(self, path):
        m = re.match(r"([A-Za-z]):[\\/](.*)", path)
        return "/mnt/%s/%s" % (m.group(1).lower(), m.group(2).replace("\\", "/")) if os.name == "nt" and m else path

    def debugfs(self, command):
        base = ["wsl.exe", "-e", "/sbin/debugfs"] if os.name == "nt" else ["debugfs"]
        return subprocess.run(base + ["-R", command, self.wsl_path(os.path.abspath(self.args.disk))],
                              capture_output=True, text=True).stdout

    def boot(self, name, drive, disk=True):
        a = self.args
        self.serial_path = os.path.join(a.out, "accounts-%s.serial.log" % name)
        open(self.serial_path, "wb").close()
        vars_path = os.path.join(a.out, "vars.fd")
        with open(os.path.join(a.firmware, a.vars_name), "rb") as src, open(vars_path, "wb") as dst:
            dst.write(src.read())
        qmp_addr = "tcp:127.0.0.1:%d" % a.qmp_port
        cmd = [a.qemu,
               "-drive", "if=pflash,format=raw,readonly=on,file=%s" % os.path.join(a.firmware, a.code_name),
               "-drive", "if=pflash,format=raw,file=%s" % vars_path,
               "-drive", "file=%s,media=cdrom" % a.iso,
               "-device", "qemu-xhci,id=usb", "-device", "usb-kbd,bus=usb.0", "-device", "usb-mouse,bus=usb.0",
               "-m", "2G", "-smp", "2", "-display", "none", "-monitor", "none",
               "-qmp", "%s,server=on,wait=off" % qmp_addr,
               "-serial", "file:%s" % self.serial_path, "-no-reboot"]
        if disk:
            cmd += ["-drive", "id=disk0,file=%s,if=none,format=raw" % os.path.abspath(a.disk),
                    "-device", "ich9-ahci,id=ahci", "-device", "ide-hd,drive=disk0,bus=ahci.0"]
        cmd += ["-accel", "whpx,kernel-irqchip=off"] if a.whpx else ["-accel", "kvm", "-cpu", "max,+tsc"]
        qemu = subprocess.Popen(cmd)
        try:
            self.qmp = Qmp(qmp_addr)
            self.check(self.wait_serial(r"\[graphics\.compositor\] ready", 180), "%s: the compositor is up" % name)
            time.sleep(2)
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

    def first(self):
        self.check(self.wait_serial(r"\[greeter\] first start: make an account", 20), "an empty disk asks for an account")
        # The onboarding (Figma 10a-10d): Welcome, Your account, Root password.
        self.check(self.wait_serial(r"\[greeter\] onboarding: welcome", 5), "it starts with the welcome (10a)")
        time.sleep(1.5)
        self.shot("welcome")
        self.key("ret", wait=1)
        self.check(self.wait_serial(r"\[greeter\] onboarding: account", 5), "Enter: your account (10b)")
        self.type_text("Maya Chen")
        self.key("tab", "tab")          # the user name (made from the name: maya), then the password
        self.type_text(PASSWORD)
        self.key("tab")
        self.type_text(PASSWORD)
        self.shot("account")
        self.key("ret", wait=1)
        self.check(self.wait_serial(r"\[greeter\] onboarding: root", 5), "Enter: the root password (10c)")
        self.type_text("short")
        self.key("tab")
        self.type_text("other")
        self.key("ret", wait=1)
        self.shot("root-mismatch")
        self.check(self.count(r"made the account") == 0, "passwords that don't match are refused")
        self.key("tab", "tab", "tab", "tab")   # back to the first field (confirm, check box, Back, Finish, ...)
        self.key("backspace", "backspace", "backspace", "backspace", "backspace")
        self.type_text(ROOT_PASSWORD)
        self.key("tab")
        self.key("backspace", "backspace", "backspace", "backspace", "backspace")
        self.type_text(ROOT_PASSWORD)
        self.shot("root")
        self.key("ret", wait=0.5)
        self.check(self.wait_serial(r"\[greeter\] made the account maya", 15), "Finish makes the account (maya)")
        self.check(self.wait_serial(r"\[greeter\] set root's password", 5), "and sets root's password")
        self.check(self.wait_serial(r"\[greeter\] onboarding: ready", 5), "Hi, Maya (10d)")
        self.shot("ready")
        self.check(self.wait_serial(r"\[greeter\] signed in maya", 15), "and signs in")
        time.sleep(2)
        self.shot("desktop")
        self.qmp.keys("meta_l", "t")
        self.check(self.wait_serial(r"title=Terminal", 30), "a terminal opens")
        time.sleep(4)
        self.run_line("whoami > who.txt; echo $HOME >> who.txt; pwd >> who.txt; sync", 3)
        # su: root's password (set above) gives a root command; a wrong one doesn't.
        self.run_line("su -c whoami > su.txt; sync", 1.5)
        self.type_text(ROOT_PASSWORD)
        self.key("ret", wait=3)
        self.check(self.wait_serial(r"\[accounts\] su: became root", 5), "su with root's password becomes root")
        self.run_line("su -c whoami 2> bad.txt; sync", 1.5)
        self.type_text("wrong1")
        self.key("ret", wait=4)
        self.check(self.wait_serial(r"\[accounts\] su: a wrong password for root", 5), "a wrong one is refused")
        # Lock, a wrong password, the right one.
        self.qmp.keys("meta_l", "l")
        self.check(self.wait_serial(r"\[greeter\] locked", 10), "Super+L locks")
        time.sleep(1.5)
        self.shot("lock")
        self.key("spc", wait=1)
        self.shot("sign-in")
        self.type_text("nope")
        self.key("ret", wait=1.5)
        self.check(self.wait_serial(r"\[greeter\] wrong password for maya", 10), "a wrong password is refused")
        self.shot("wrong")
        self.type_text(PASSWORD)
        self.key("ret", wait=1.5)
        self.check(self.wait_serial(r"\[greeter\] signed in maya", 10, 2), "the right one signs in again")
        time.sleep(1)
        self.check(self.count(r"title=Terminal") == 1, "and the terminal is still there")

        # Settings › Other users: add Sam by keyboard (Tab to Add user: the
        # breadcrumb, the back button, then the page's first control).
        self.key("meta_l", wait=1)
        self.type_text("settings")
        time.sleep(1)
        self.key("ret")
        self.check(self.wait_serial(r"\[settings\] page home", 30), "Settings opens as maya")
        time.sleep(2)
        self.qmp.keys("ctrl", "f")
        time.sleep(0.4)
        self.type_text("add another user")
        time.sleep(0.8)
        self.key("ret")
        self.check(self.wait_serial(r"\[settings\] page users", 10), "searching opens Other users")
        time.sleep(1.5)
        self.key("tab", "tab", "tab", "ret", wait=0.6)
        self.shot("add-user")
        self.type_text("sam")
        self.key("tab")
        self.type_text("Sam Park")
        self.key("tab")
        self.type_text("Sam12345")
        self.key("tab")
        self.type_text("Sam12345")
        self.key("ret", wait=2)
        self.check(self.wait_serial(r"\[accounts\] added sam", 10), "the form adds Sam")
        self.shot("users")
        self.qmp.keys("ctrl", "w")
        time.sleep(1)

        # Switch user: Sam signs in; Maya's terminal waits, minimized.
        self.account_menu(2)
        time.sleep(1)
        self.shot("switch")   # someone else (Sam) is chosen already
        self.type_text("Sam12345")
        self.key("ret", wait=2)
        self.check(self.wait_serial(r"\[greeter\] signed in sam", 10), "Switch user, then Sam signs in")
        self.qmp.keys("meta_l", "t")
        self.check(self.wait_serial(r"title=Terminal", 30, 2), "Sam's terminal opens")
        time.sleep(4)
        self.run_line("whoami > who.txt; sync", 3)
        self.shot("sam")

        # Sam signs out; Maya comes back to her terminal.
        self.account_menu(3)
        self.check(self.wait_serial(r"\[greeter\] signing out sam", 10), "Sam signs out")
        time.sleep(1.5)
        self.type_text(PASSWORD)
        self.key("ret", wait=2)
        self.check(self.wait_serial(r"\[greeter\] signed in maya", 10, 3), "Maya signs back in")
        time.sleep(1)
        self.shot("maya-back")

    def second(self):
        self.check(self.wait_serial(r"\[accounts\] read 3 accounts from /config/users.db", 30),
                   "second start: the accounts come from the disk")
        self.check(self.wait_serial(r"\[greeter\] lock screen", 20), "the lock screen")
        time.sleep(1.5)
        self.key("ret", wait=1)
        self.type_text(PASSWORD)
        self.key("ret", wait=1.5)
        self.check(self.wait_serial(r"\[greeter\] signed in maya", 10), "maya signs in with her password")

    def live(self):
        self.check(self.wait_serial(r"\[greeter\] lock screen", 20), "the live image: the lock screen")
        time.sleep(1.5)
        self.key("spc", wait=1)
        self.shot("live-sign-in")
        self.key("ret", wait=1.5)
        self.check(self.wait_serial(r"\[greeter\] signed in live", 10), "Live signs in with the button (Enter)")

    def run(self):
        os.makedirs(self.args.out, exist_ok=True)
        self.boot("first", self.first)
        time.sleep(2)
        who = self.debugfs("cat /Users/maya/who.txt").split()
        self.check(who[:3] == ["maya", "/Users/maya", "/Users/maya"], "the terminal ran as maya in /Users/maya", " ".join(who))
        db = self.debugfs("cat /config/users.db")
        self.check(re.search(r"^1000:1000:1:maya:Maya Chen:[0-9a-f]{32}:[0-9a-f]{64}:/Users/maya:", db, re.M) is not None,
                   "/config/users.db has maya (administrator, salted hash)", db.strip().splitlines()[-1] if db.strip() else "")
        self.check(PASSWORD not in db, "and not her password")
        self.check(re.search(r"^0:0:5:root:", db, re.M) is not None and ROOT_PASSWORD not in db,
                   "root has a password of its own, stays off the sign-in screen, and it isn't kept in clear",
                   ([l for l in db.splitlines() if ":root:" in l] or ["no root line"])[0][:24])
        su = self.debugfs("cat /Users/maya/su.txt").strip()
        self.check(su == "root", "su -c whoami printed root", repr(su))
        bad = self.debugfs("cat /Users/maya/bad.txt").strip()
        self.check("isn't right" in bad, "and the wrong password said so", repr(bad))
        sam = self.debugfs("cat /Users/sam/who.txt").strip()
        self.check(sam == "sam", "Sam's terminal ran as sam", repr(sam))
        self.check("sam:Sam Park" in db, "/config/users.db has Sam")
        self.boot("second", self.second)
        self.boot("live", self.live, disk=False)
        print("[accounts] SCORE pass=%d fail=%d" % (self.passed, self.failed), flush=True)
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
    ap.add_argument("--qmp-port", type=int, default=18455)
    ap.add_argument("--whpx", action="store_true")
    return Check(ap.parse_args()).run()


if __name__ == "__main__":
    sys.exit(main())
