#!/usr/bin/env python3
"""The Store's window (plans/store.md), checked in QEMU.

Boots the system image on an ext4 root whose /config/store.conf points at
tools/store/server.py on the host, and works the window over QMP like a user:
the start menu opens it, the catalog arrives, a search finds an app, Get
installs it after the two things it needs, the item's page, Uninstall (a
sheet), the Library, Developer tools, then Get again and Open. Then the disk
is read with debugfs. Run by tools/store/run-window-check.sh.

  python window-check.py --qemu QEMU.exe --firmware DIR --iso ISO --disk EXT4.img --out OUT_DIR [--whpx]
"""
import argparse
import os
import re
import subprocess
import sys
import time

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, "..", "netsurf-suite"))
sys.path.insert(0, os.path.join(here, "..", "start-check"))
from drive import Qmp  # noqa: E402
from check import Check, differing, COMPOSITOR  # noqa: E402

NAV_W = 280
HEADER_H = 92


class StoreCheck(Check):
    def check(self, ok, name, detail=""):
        print("[store-window] %s: %s%s" % ("PASS" if ok else "FAIL", name, (" (%s)" % detail) if detail else ""), flush=True)
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        return ok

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
               "-device", "virtio-net-pci,disable-legacy=on,disable-modern=off,netdev=net0", "-netdev", "user,id=net0",
               "-m", "2G", "-smp", "2", "-display", "none", "-monitor", "none",
               "-qmp", "%s,server=on,wait=off" % qmp_addr,
               "-fw_cfg", "name=opt/instantos/autologin,string=root",
               "-serial", "file:%s" % self.serial_path, "-no-reboot"]
        cmd += ["-accel", "whpx,kernel-irqchip=off"] if a.whpx else ["-accel", "kvm", "-cpu", "max,+tsc"]
        qemu = subprocess.Popen(cmd)
        try:
            self.qmp = Qmp(qmp_addr)
            self.check(self.wait_serial(COMPOSITOR + r"ready", 180), "the desktop is up")
            time.sleep(3)
            self.drive()
            time.sleep(3)    # the disk's last writes (the journal commits each second)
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
        print("[store-window] SCORE pass=%d fail=%d" % (self.passed, self.failed), flush=True)
        return 0 if self.failed == 0 else 1

    def search(self, text):
        self.qmp.keys("ctrl", "f")
        time.sleep(0.5)
        self.qmp.keys("ctrl", "a")
        time.sleep(0.2)
        self.type_text(text)
        time.sleep(1.5)

    def drive(self):
        desktop = self.shot("desktop")
        self.tap_super()
        self.type_text("store")
        time.sleep(1)
        self.qmp.keys("ret")
        self.check(self.wait_serial(r"\[store\] page home", 30), "the Store opens from the start menu")
        ok = self.wait_serial(r"\[store\] catalog: 5 items\n", 60)
        self.check(ok, "the catalog arrives", "".join(re.findall(r"\[store\] (?:catalog|error)[^\n]*", self.serial())[-2:]))
        m = None
        if self.wait_serial(r"x=-?\d+ y=-?\d+ w=\d+ h=\d+ title=Store", 10):
            m = re.search(r"x=(-?\d+) y=(-?\d+) w=(\d+) h=(\d+) title=Store", self.serial())
        if not self.check(m is not None, "its window is placed") or not ok:
            return
        wx, wy, ww, wh = (int(v) for v in m.groups())
        ox, oy = wx + 1, wy + 40
        view_w = ww - NAV_W
        col_w = min(880, view_w - 64)
        col_x = (view_w - col_w) // 2
        time.sleep(2)
        home = self.shot("home")
        frac = differing(desktop, home, (ox + NAV_W + 20, oy + 100, ox + ww - 20, oy + 420))
        self.check(frac > 0.2, "Home is drawn", "%.0f%% changed" % (100 * frac))

        # Search, and Get from the result's row.
        self.search("hello")
        self.check(self.wait_serial(r"\[store\] page search", 10), "typing searches")
        self.shot("search")
        action = (ox + NAV_W + col_x + col_w - 108, oy + HEADER_H + 36 + 32)
        chevron = (ox + NAV_W + col_x + col_w - 32, action[1])
        self.click_at(*action)
        self.check(self.wait_serial(r"\[store\] job install hello", 10), "Get starts the install")
        time.sleep(0.6)
        self.shot("installing")
        self.check(self.wait_serial(r"\[store\] done", 120), "the install finishes",
                   "".join(re.findall(r"\[store\] error[^\n]*", self.serial())[-1:]))
        order = re.findall(r"\[store\] installed (\S+)", self.serial())
        self.check(order == ["liba", "tool", "hello"], "what it needs is installed first", " ".join(order))
        self.wait_serial(r"\[store\] catalog: 5 items\n", 20, 2)
        time.sleep(1.5)

        # The item's page; Uninstall asks first.
        self.click_at(*chevron)
        self.check(self.wait_serial(r"\[store\] page item:hello", 10), "the row opens the item's page")
        time.sleep(1.5)
        self.shot("item")
        self.click_at(ox + NAV_W + col_x + col_w - 24 - 52, oy + HEADER_H + 8 + 48)
        time.sleep(1)
        sheet = self.shot("uninstall-sheet")
        self.check(self.count(r"\[store\] job remove") == 0, "Uninstall asks first")
        self.qmp.keys("ret")
        self.check(self.wait_serial(r"\[store\] removed hello", 30), "and then removes it")
        self.wait_serial(r"\[store\] catalog: 5 items\n", 20, 3)
        time.sleep(1.5)

        # The nav pane: Library (what hello needed is still there), Developer tools.
        self.click_at(ox + 140, oy + wh - 92 + 18)
        self.check(self.wait_serial(r"\[store\] page library", 10), "Library opens from the nav pane")
        time.sleep(1)
        library = self.shot("library")
        self.check(differing(sheet, library, (ox + NAV_W + 20, oy + 100, ox + ww - 20, oy + 300)) > 0.02, "Library is drawn")
        self.click_at(ox + 140, oy + 68 + 2 * 40 + 18)
        self.check(self.wait_serial(r"\[store\] page dev", 10), "Developer tools opens")
        time.sleep(1)
        self.shot("dev")

        # Get it again (the download is kept), then Open.
        self.search("hello")
        self.wait_serial(r"\[store\] page search", 10, 2)
        time.sleep(1)
        self.click_at(*action)
        self.check(self.wait_serial(r"\[store\] done", 60, 3), "Get again")
        self.wait_serial(r"\[store\] catalog: 5 items\n", 20, 4)
        time.sleep(2)
        windows = self.count(COMPOSITOR + r"window id=")
        self.click_at(*action)
        self.check(self.wait_serial(r"\[store\] opened Hello", 10), "Open starts the app")
        self.check(self.wait_serial(COMPOSITOR + r"window id=", 15, windows + 1), "its window appears")
        time.sleep(1)
        self.shot("opened")

    def files(self):
        apps = self.debugfs("ls -l /Apps/Hello")
        self.check("app.json" in apps and "hello.app" in apps, "the app is in /Apps on the disk", apps.strip()[-120:])
        usr = self.debugfs("ls -l /usr/bin")
        self.check("tool" in usr, "what it needs is in /usr/bin")
        record = self.debugfs("cat /config/store/installed/hello")
        self.check("f /Apps/Hello/app.json" in record, "its files are recorded", record.strip()[:80])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--firmware", required=True)
    ap.add_argument("--code-name", default="edk2-x86_64-code.fd")
    ap.add_argument("--vars-name", default="edk2-i386-vars.fd")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--disk", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--qmp-port", type=int, default=18457)
    ap.add_argument("--whpx", action="store_true")
    args = ap.parse_args()
    check = StoreCheck(args)
    check.serial_path = os.path.join(args.out, "store.serial.log")
    return check.run()


if __name__ == "__main__":
    sys.exit(main())
