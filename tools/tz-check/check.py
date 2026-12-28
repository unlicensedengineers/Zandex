#!/usr/bin/env python3
"""The time zone in the OS (Windows' Python, WHPX, headless; about a minute):
    wsl bash tools/tz-check/make-disk.sh build/tz-check.img
    python tools/tz-check/check.py --iso build/iboot.iso --disk build/tz-check.img --out build/tz-check
Boots the disk twice; autorun.sh on it does the checks and restarts."""
import argparse, os, re, shutil, subprocess, sys, time

p = argparse.ArgumentParser()
p.add_argument("--iso", required=True)
p.add_argument("--disk", required=True)
p.add_argument("--out", required=True)
p.add_argument("--qemu", default=r"C:\Program Files\qemu\qemu-system-x86_64.exe")
p.add_argument("--firmware", default=r"C:\Program Files\qemu\share")
a = p.parse_args()
os.makedirs(a.out, exist_ok=True)
variables = os.path.join(a.out, "vars.fd")
shutil.copy(os.path.join(a.firmware, "edk2-i386-vars.fd"), variables)
ok = True
for boot in ("first", "second"):
    log = os.path.join(a.out, boot + ".log")
    if os.path.exists(log):
        os.remove(log)
    qemu = subprocess.Popen([
        a.qemu, "-machine", "q35", "-accel", "whpx,kernel-irqchip=off", "-m", "2G", "-smp", "2", "-display", "none",
        "-drive", "if=pflash,format=raw,readonly=on,file=" + os.path.join(a.firmware, "edk2-x86_64-code.fd"),
        "-drive", "if=pflash,format=raw,file=" + variables,
        "-drive", "file=%s,format=raw,if=none,id=d" % a.disk, "-device", "ich9-ahci,id=ahci",
        "-device", "ide-hd,drive=d,bus=ahci.0", "-cdrom", a.iso, "-boot", "d", "-nic", "none",
        "-fw_cfg", "name=opt/instantos/autologin,string=root", "-serial", "file:" + log, "-no-reboot"])
    end, text = time.time() + 120, ""
    while time.time() < end and qemu.poll() is None:
        time.sleep(0.5)
        text = open(log, errors="replace").read() if os.path.exists(log) else ""
        if re.search(r"\[tzcheck\] SCORE", text):
            end = min(end, time.time() + 15)   # it restarts by itself, its disk flushed
    if qemu.poll() is None:
        qemu.kill()
    qemu.wait()
    text = open(log, errors="replace").read()
    print("\n".join(re.findall(r"\[(?:tzcheck\] .*|settings-manager\] time zone.*)", text)))
    line = re.search(r"\[tzcheck\] SCORE \w+ pass=(\d+) fail=(\d+)", text)
    if not line or line[2] != "0" or "User process crash" in text:
        ok = False
        if not line:
            print(boot + ": no score; the log's end:\n" + "\n".join(text.splitlines()[-15:]))
print("[tz-check] " + ("OK" if ok else "FAILED"))
sys.exit(0 if ok else 1)
