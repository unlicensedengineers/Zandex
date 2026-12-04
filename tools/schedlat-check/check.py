#!/usr/bin/env python3
"""How a media-like thread fares beside CPU hogs (outside/iUserApps/net-tools/
src/schedlat.c), checked in QEMU.

Boots the system image with 4 CPUs (as the PC's i3) on an empty ext4 root,
opens a terminal and runs schedlat alone and beside HOGS spinning processes,
then reads the two reports off the disk (debugfs). Passes when, beside the
hogs, the thread misses at most 1% of its periods and wakes 2 ms late at most
in 2% of them.

  python check.py --qemu QEMU.exe --firmware DIR --iso ISO --disk EXT4.img --out OUT_DIR [--whpx] [--hogs N]
"""
import argparse
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "netsurf-suite"))
from drive import Qmp  # noqa: E402

KEYS = {" ": ("spc",), "-": ("minus",), ">": ("shift", "dot"), ".": ("dot",), ";": ("semicolon",), "/": ("slash",)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--firmware", required=True)
    ap.add_argument("--iso", required=True)
    ap.add_argument("--disk", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--whpx", action="store_true")
    ap.add_argument("--hogs", type=int, default=8)
    ap.add_argument("--seconds", type=int, default=10)
    ap.add_argument("--work", type=int, default=3, help="ms of work per 10 ms period")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    serial = os.path.join(a.out, "serial.log")
    open(serial, "wb").close()
    vars_path = os.path.join(a.out, "vars.fd")
    open(vars_path, "wb").write(open(os.path.join(a.firmware, "edk2-i386-vars.fd"), "rb").read())
    cmd = [a.qemu,
           "-drive", "if=pflash,format=raw,readonly=on,file=" + os.path.join(a.firmware, "edk2-x86_64-code.fd"),
           "-drive", "if=pflash,format=raw,file=" + vars_path,
           "-drive", "file=%s,media=cdrom" % a.iso,
           "-drive", "id=disk0,file=%s,if=none,format=raw" % os.path.abspath(a.disk),
           "-device", "ich9-ahci,id=ahci", "-device", "ide-hd,drive=disk0,bus=ahci.0",
           "-device", "qemu-xhci,id=usb", "-device", "usb-kbd,bus=usb.0", "-device", "usb-mouse,bus=usb.0",
           "-m", "3G", "-smp", "4", "-display", "none", "-monitor", "none",
           "-fw_cfg", "name=opt/instantos/autologin,string=root",
           "-qmp", "tcp:127.0.0.1:18464,server=on,wait=off", "-serial", "file:" + serial, "-no-reboot"]
    cmd += ["-accel", "whpx,kernel-irqchip=off"] if a.whpx else ["-accel", "kvm", "-cpu", "max,+tsc"]
    q = subprocess.Popen(cmd)
    try:
        qmp = Qmp("tcp:127.0.0.1:18464")

        def typ(text):
            for ch in text:
                qmp.keys(*(KEYS[ch] if ch in KEYS else ("shift", ch.lower()) if ch.isupper() else (ch,)))
                time.sleep(0.06)
        end = time.time() + 180
        while b"graphics.compositor] ready" not in open(serial, "rb").read() and time.time() < end:
            time.sleep(0.5)
        time.sleep(3)
        qmp.keys("meta_l", "t")
        time.sleep(6)
        typ("schedlat -w %d -t %d > /alone.txt; schedlat -w %d -H %d -t %d > /hogs.txt; sync" % (a.work, a.seconds, a.work, a.hogs, a.seconds))
        qmp.keys("ret")
        time.sleep(2 * a.seconds + 12)
    finally:
        try:
            qmp.cmd("quit")
        except Exception:
            pass
        q.wait(15)
    disk = subprocess.run(["wsl.exe", "-e", "wslpath", "-a", os.path.abspath(a.disk).replace("\\", "/")],
                          capture_output=True, text=True).stdout.strip() if os.name == "nt" else os.path.abspath(a.disk)
    base = ["wsl.exe", "-e", "/sbin/debugfs"] if os.name == "nt" else ["debugfs"]
    ok = True
    for name in ("alone", "hogs"):
        text = subprocess.run(base + ["-R", "cat /%s.txt" % name, disk], capture_output=True, text=True).stdout.strip()
        print("[schedlat] %s: %s" % (name, text or "(no report)"), flush=True)
        m = re.search(r"wakes=(\d+) late>2ms=(\d+) max=(\d+)us avg=(\d+)us missed=(\d+)", text)
        if not m:
            ok = False
            continue
        wakes, late2, _, _, missed = (int(v) for v in m.groups())
        if name == "hogs":
            ok = ok and wakes > 0 and missed * 100 <= wakes and late2 * 50 <= wakes
    print("[schedlat] %s" % ("PASS" if ok else "FAIL"), flush=True)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
