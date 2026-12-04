#!/usr/bin/env python3
"""The installer window (outside/iUserApps/installer; Figma "08 · Installer"),
checked in QEMU like a user would use it.

1. The live image (the ISO) with a disk holding an EFI system partition and
   another system's partition ("Linux", ext4): Live signs in with its button,
   the installer opens by itself, Install now, the type (a clean install: no
   InstantOS on the disk), Where (Down picks Linux; the red warning), the
   erase sheet (Tab to "Erase Linux and install", Enter), the progress, Done;
   Restart now restarts.
2. No CD: the firmware starts the installed system from the boot entry the
   installer made, which shows the first start (make an account).
3. On the host: partition 2 has the InstantOS type and a clean ext4 with
   /.installed, and \\EFI\\InstantOS holds iboot.efi, kernel.efi and initrd.

  python check.py --qemu QEMU.exe --firmware DIR --iso ISO --disk DISK.img --out OUT_DIR [--whpx]
  (the disk from tools/installer-check/make-disk.sh)
"""
import argparse
import os
import re
import shlex
import shutil
import subprocess
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "netsurf-suite"))
from drive import Qmp  # noqa: E402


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
            time.sleep(0.25)
        return False

    def check(self, ok, name, detail=""):
        print("[installer] %s: %s%s" % ("PASS" if ok else "FAIL", name, (" (%s)" % detail) if detail else ""), flush=True)
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        return ok

    def shot(self, name):
        self.shots += 1
        return self.qmp.screendump(os.path.abspath(os.path.join(self.args.out, "installer-%02d-%s.ppm" % (self.shots, name))))

    def key(self, *names, wait=0.5):
        for n in names:
            self.qmp.keys(n)
            time.sleep(wait)

    def wsl_path(self, path):
        m = re.match(r"([A-Za-z]):[\\/](.*)", path)
        return "/mnt/%s/%s" % (m.group(1).lower(), m.group(2).replace("\\", "/")) if os.name == "nt" and m else path

    def tool(self, *argv):
        # A login shell: sfdisk, debugfs and mtools are in /sbin and /usr/bin.
        line = " ".join(shlex.quote(a) for a in argv)
        base = ["wsl.exe", "-e", "bash", "-lc", line] if os.name == "nt" else ["bash", "-lc", line]
        return subprocess.run(base, capture_output=True, text=True)

    def boot(self, name, drive, cd):
        a = self.args
        self.serial_path = os.path.join(a.out, "installer-%s.serial.log" % name)
        open(self.serial_path, "wb").close()
        qmp_addr = "tcp:127.0.0.1:%d" % a.qmp_port
        cmd = [a.qemu,
               "-drive", "if=pflash,format=raw,readonly=on,file=%s" % os.path.join(a.firmware, a.code_name),
               "-drive", "if=pflash,format=raw,file=%s" % self.vars_path,
               "-device", "qemu-xhci,id=usb", "-device", "usb-kbd,bus=usb.0", "-device", "usb-mouse,bus=usb.0",
               "-drive", "id=disk0,file=%s,if=none,format=raw" % os.path.abspath(a.disk),
               "-device", "ich9-ahci,id=ahci", "-device", "ide-hd,drive=disk0,bus=ahci.0",
               "-m", "2G", "-smp", "2", "-display", "none", "-monitor", "none",
               "-qmp", "%s,server=on,wait=off" % qmp_addr,
               "-serial", "file:%s" % self.serial_path, "-no-reboot"]
        if cd:
            cmd += ["-drive", "file=%s,media=cdrom" % a.iso]
        cmd += ["-accel", "whpx,kernel-irqchip=off"] if a.whpx else ["-accel", "kvm", "-cpu", "max,+tsc"]
        qemu = subprocess.Popen(cmd)
        try:
            self.qmp = Qmp(qmp_addr)
            drive(qemu)
        finally:
            try:
                self.qmp.cmd("quit")
            except Exception:
                pass
            try:
                qemu.wait(15)
            except Exception:
                qemu.kill()

    def install(self, qemu):
        self.check(self.wait_serial(r"\[greeter\] lock screen", 240), "the live image shows the lock screen")
        time.sleep(1.5)
        self.key("spc", wait=1)
        self.key("ret", wait=1.5)
        self.check(self.wait_serial(r"\[greeter\] signed in live", 15), "Live signs in")
        self.check(self.wait_serial(r"\[greeter\] opened the installer", 10), "the installer opens by itself")
        self.check(self.wait_serial(r"title=Install InstantOS", 30), "its window is up")
        self.check(self.wait_serial(r"\[installer\] page welcome", 10), "on Get started")
        time.sleep(2)
        self.shot("welcome")
        self.key("ret", wait=1.5)
        self.check(self.wait_serial(r"\[installer\] page type", 10), "Install now: the type of install")
        self.shot("type")
        self.key("ret", wait=1.5)
        self.check(self.wait_serial(r"\[installer\] page where", 10), "a clean install: where to install")
        time.sleep(1)
        self.shot("where")
        self.key("down", wait=1)
        self.shot("where-linux")
        self.key("ret", wait=1.5)
        self.shot("erase-sheet")
        self.key("tab", wait=0.6)
        self.key("ret", wait=1)
        self.check(self.wait_serial(r"\[installer\] page installing", 10), "erasing Linux starts the install")
        time.sleep(6)
        self.shot("installing")
        ok = self.wait_serial(r"\[installer\] page (done|failed)", 900)
        self.check(ok and self.count(r"\[installer\] page done") == 1, "the install finishes",
                   "failed" if self.count(r"\[installer\] page failed") else "")
        self.check(self.count(r"\[efi\] a variable was set") >= 2, "the boot entry and boot order were set")
        time.sleep(2)
        self.shot("done")
        self.key("ret", wait=1)   # Restart now: QEMU stops (-no-reboot)
        try:
            qemu.wait(60)
            self.check(True, "Restart now restarts")
        except Exception:
            self.check(False, "Restart now restarts")

    def installed(self, qemu):
        self.check(self.wait_serial(r"\[boot\] installed system", 240), "the boot entry starts the installed system")
        self.check(self.wait_serial(r"\[greeter\] first start: make an account", 120), "which asks for an account")
        time.sleep(2)
        self.shot("first-start")

    def run(self):
        a = self.args
        os.makedirs(a.out, exist_ok=True)
        self.vars_path = os.path.join(a.out, "vars.fd")
        shutil.copyfile(os.path.join(a.firmware, a.vars_name), self.vars_path)
        self.boot("live", self.install, cd=True)
        time.sleep(2)
        disk = self.wsl_path(os.path.abspath(a.disk))
        dump = self.tool("sfdisk", "--part-type", disk, "2").stdout.strip().lower()
        self.check(dump == "9566fa50-7665-4f44-962e-113fd99cdc87", "partition 2 has the InstantOS type", dump)
        start = str(int(re.search(r"img2 : start=\s*(\d+)", self.tool("sfdisk", "-d", disk).stdout).group(1)) * 512)
        listing = self.tool("debugfs", "-R", "stat /.installed", "%s?offset=%s" % (disk, start)).stdout
        self.check("Inode:" in listing, "/.installed is on it")
        esp = self.tool("mdir", "-b", "-i", "%s@@1048576" % disk, "::/EFI/InstantOS").stdout.lower()
        self.check(all(n in esp for n in ("iboot.efi", "kernel.efi", "initrd")), "\\EFI\\InstantOS has the boot files",
                   " ".join(esp.split()))
        self.boot("installed", self.installed, cd=False)
        print("[installer] SCORE pass=%d fail=%d" % (self.passed, self.failed), flush=True)
        return 0 if self.failed == 0 else 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--firmware", required=True)
    ap.add_argument("--code-name", default="edk2-x86_64-code.fd")
    ap.add_argument("--vars-name", default="edk2-i386-vars.fd")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--disk", required=True, help="tools/installer-check/make-disk.sh's disk")
    ap.add_argument("--out", required=True)
    ap.add_argument("--qmp-port", type=int, default=18457)
    ap.add_argument("--whpx", action="store_true")
    return Check(ap.parse_args()).run()


if __name__ == "__main__":
    sys.exit(main())
