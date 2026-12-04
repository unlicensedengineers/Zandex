#!/usr/bin/env python3
"""The compositor's screenshots (PrintScreen, Shift+PrintScreen), checked in QEMU.

Boots the system image (build/iboot.iso) on an empty ext4 root disk, opens the
file browser, then over QMP: PrintScreen (the whole screen, compared with
QEMU's screendump taken just before), PrintScreen twice at once (a second
file, `_2` when in the same second), Shift+PrintScreen and a drag (the screen
dims, the hint shows, the area saved matches the screen), Shift+PrintScreen
and Escape (nothing saved, the file browser still there: Escape did not reach
it), Shift+PrintScreen and Enter (the whole frozen screen). Then it reads
/root/Pictures off the disk with debugfs (WSL's on Windows) and decodes every
PNG (standard library only).

  python check.py --qemu QEMU.exe --firmware DIR --iso ISO --disk EXT4.img --out OUT_DIR [--whpx] [--gl]

`--gl` writes `gl` to /display.cfg first (the GL backend on Mesa's softpipe).
"""
import argparse
import os
import re
import struct
import subprocess
import sys
import time
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "netsurf-suite"))
from drive import Image, Qmp  # noqa: E402


def decode_png(data):
    """(width, height, RGB bytes) of an 8-bit RGBA or RGB PNG."""
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    pos, idat, width = 8, b"", None
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + length]
        if zlib.crc32(kind + body) != struct.unpack(">I", data[pos + 8 + length:pos + 12 + length])[0]:
            raise ValueError("bad CRC in %s" % kind)
        if kind == b"IHDR":
            width, height, depth, colour = struct.unpack(">IIBB", body[:10])
            assert depth == 8 and colour in (2, 6), (depth, colour)
            bpp = 4 if colour == 6 else 3
        elif kind == b"IDAT":
            idat += body
        pos += 12 + length
    raw = zlib.decompress(idat)
    stride = width * bpp
    out = bytearray(height * stride)
    prev = bytearray(stride)
    i = 0
    for y in range(height):
        f = raw[i]
        line = bytearray(raw[i + 1:i + 1 + stride])
        i += 1 + stride
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + b) & 255
            elif f == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        out[y * stride:(y + 1) * stride] = line
        prev = line
    if bpp == 4:
        rgb = bytearray(width * height * 3)
        rgb[0::3], rgb[1::3], rgb[2::3] = out[0::4], out[1::4], out[2::4]
        alpha_ok = all(v == 255 for v in out[3::4])
        return width, height, bytes(rgb), alpha_ok
    return width, height, bytes(out), True


def differing(a, aw, box_a, b, bw, box_b, skip=None, tolerance=10):
    """Fraction of pixels of two equal-sized boxes that differ (skip: a box in a's coordinates)."""
    ax, ay, w, h = box_a
    bx, by = box_b
    bad = total = 0
    for y in range(h):
        for x in range(0, w, 2):
            if skip and skip[0] <= ax + x < skip[2] and skip[1] <= ay + y < skip[3]:
                continue
            pa = ((ay + y) * aw + ax + x) * 3
            pb = ((by + y) * bw + bx + x) * 3
            total += 1
            if max(abs(a[pa + k] - b[pb + k]) for k in range(3)) > tolerance:
                bad += 1
    return bad / max(1, total)


def mean(img, box):
    x0, y0, x1, y1 = box
    s = n = 0
    for y in range(y0, y1, 4):
        row = img.pixels[(y * img.width + x0) * 3:(y * img.width + x1) * 3]
        s += sum(row[::12])
        n += len(row[::12])
    return s / max(1, n)


class Check:
    def __init__(self, args):
        self.args = args
        self.serial_path = os.path.join(args.out, "shot.serial.log")
        self.passed = self.failed = 0
        self.pointer = None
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

    def saved(self):
        return re.findall(r"\[graphics\.compositor\] screenshot saved: (\S+\.png)", self.serial())

    def check(self, ok, name, detail=""):
        print("[shot] %s: %s%s" % ("PASS" if ok else "FAIL", name, (" (%s)" % detail) if detail else ""), flush=True)
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        return ok

    def shot(self, name):
        self.shots += 1
        path = os.path.abspath(os.path.join(self.args.out, "shot-%02d-%s.ppm" % (self.shots, name)))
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

    def press(self, down):
        self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": down, "button": "left"}}])
        time.sleep(0.2)

    def wait_saved(self, before, timeout=30):
        end = time.time() + timeout
        while time.time() < end:
            s = self.saved()
            if len(s) > before:
                return s[before:]
            time.sleep(0.2)
        return []

    def debugfs(self, *commands):
        disk = os.path.abspath(self.args.disk)
        cmd = []
        for c in commands:
            cmd += ["-R", c] if len(commands) == 1 else []
        if os.name == "nt":
            m = re.match(r"([A-Za-z]):[\\/](.*)", disk)
            disk = "/mnt/%s/%s" % (m.group(1).lower(), m.group(2).replace("\\", "/"))
            base = ["wsl.exe", "-e", "/sbin/debugfs"]
        else:
            base = ["debugfs"]
        if len(commands) > 1:
            return subprocess.run(base + ["-w", "-f", "-", disk], input="\n".join(commands) + "\n",
                                  capture_output=True, text=True).stdout
        return subprocess.run(base + cmd + [disk], capture_output=True, text=True).stdout

    def read_file(self, path):
        out = os.path.abspath(os.path.join(self.args.out, os.path.basename(path)))
        local = out
        if os.name == "nt":
            m = re.match(r"([A-Za-z]):[\\/](.*)", out)
            local = "/mnt/%s/%s" % (m.group(1).lower(), m.group(2).replace("\\", "/"))
        self.debugfs('dump "%s" "%s"' % (path, local))
        with open(out, "rb") as f:
            return f.read()

    def run(self):
        a = self.args
        os.makedirs(a.out, exist_ok=True)
        open(self.serial_path, "wb").close()
        if a.gl:
            cfg = os.path.abspath(os.path.join(a.out, "display.cfg"))
            with open(cfg, "w") as f:
                f.write("gl\n")
            local = cfg
            if os.name == "nt":
                m = re.match(r"([A-Za-z]):[\\/](.*)", cfg)
                local = "/mnt/%s/%s" % (m.group(1).lower(), m.group(2).replace("\\", "/"))
            self.debugfs("rm /display.cfg", 'write "%s" /display.cfg' % local)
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
        self.files()
        print("[shot] SCORE pass=%d fail=%d" % (self.passed, self.failed), flush=True)
        return 0 if self.failed == 0 else 1

    def drive(self):
        slow = 6 if self.args.gl else 1
        # The file browser (Escape closes it: the cancel test needs it open).
        self.qmp.keys("meta_l", "f")
        self.check(self.wait_serial(r"title=File Browser", 30), "the file browser opens")
        time.sleep(2 * slow)
        img = self.shot("desktop")
        self.w, self.h = img.width, img.height
        self.park = (self.w - 300, 160)        # over the wallpaper, away from the hint and the area
        self.point(*self.park)
        time.sleep(1 * slow)
        self.expect = []                       # (path, screendump, area or None)

        # PrintScreen: the whole screen.
        before = len(self.saved())
        ref = self.shot("before-full")
        self.qmp.keys("print")
        got = self.wait_saved(before)
        self.check(len(got) == 1, "PrintScreen saves a screenshot", ", ".join(got))
        if got:
            self.check(re.search(r"/root/Pictures/screenshot_\d{4}-\d\d-\d\d_\d\d-\d\d-\d\d\.png$", got[0]) is not None,
                       "named ~/Pictures/screenshot_DATE_TIME.png", got[0])
            self.expect.append((got[0], ref, None))

        # Twice at once: two files, the second _2 when it is the same second.
        before = len(self.saved())
        self.qmp.keys("print")
        self.qmp.keys("print")
        got = self.wait_saved(before)
        end = time.time() + 20
        while len(got) < 2 and time.time() < end:
            time.sleep(0.3)
            got = self.saved()[before:]
        names = [os.path.basename(p) for p in got]
        same = len(got) == 2 and names[0][:30] == names[1][:30]
        self.check(len(got) == 2 and len(set(got)) == 2 and (not same or names[1].endswith("_2.png") or names[0].endswith("_2.png")),
                   "two at once make two files (_2 in the same second)", ", ".join(names))

        # Shift+PrintScreen: dimmed, the hint, then a drag.
        ref = self.shot("before-area")
        self.qmp.keys("shift", "print")
        time.sleep(1.5 * slow)
        dim = self.shot("selecting")
        box = (40, self.h // 2, 240, self.h // 2 + 100)
        self.check(mean(dim, box) < 0.75 * mean(ref, box), "Shift+PrintScreen dims the screen",
                   "%.0f -> %.0f" % (mean(ref, box), mean(dim, box)))
        # The hint is light text on a dark chip (the theme's tooltip colours):
        # light pixels where the dimmed screen has none.
        hint = 0
        for y in range(20, 60):
            row = dim.pixels[(y * dim.width + self.w // 2 - 300) * 3:(y * dim.width + self.w // 2 + 300) * 3]
            hint += sum(1 for i in range(0, len(row), 3) if min(row[i], row[i + 1], row[i + 2]) >= 180)
        self.check(hint > 50, "the hint is shown", "%d text pixels" % hint)
        x0, y0, x1, y1 = 200, 150, 520, 360
        self.point(x0, y0)
        self.press(True)
        self.steps(x1 - x0, y1 - y0)
        self.pointer = (x1, y1)
        time.sleep(0.8 * slow)
        mid = self.shot("dragging")
        inside = mean(mid, (x0 + 20, y0 + 20, x1 - 20, y1 - 20))
        self.check(abs(inside - mean(ref, (x0 + 20, y0 + 20, x1 - 20, y1 - 20))) < 12, "the selection shows undimmed",
                   "%.0f vs %.0f" % (inside, mean(ref, (x0 + 20, y0 + 20, x1 - 20, y1 - 20))))
        # Below the selection the pointer passed by: the dimmed screen only, no
        # pointer left behind (a strip along the selection's bottom edge).
        strip, bad, total = (x0, y1 + 3, x1 - 40, y1 + 34), 0, 0
        for y in range(strip[1], strip[3]):
            for x in range(strip[0], strip[2]):
                i = (y * self.w + x) * 3
                total += 1
                if max(abs(mid.pixels[i + k] - ref.pixels[i + k] * 115 // 256) for k in range(3)) > 12:
                    bad += 1
        self.check(bad / max(1, total) < 0.01, "no pointer trails on the dimmed screen", "%d of %d pixels" % (bad, total))
        before = len(self.saved())
        self.press(False)
        got = self.wait_saved(before)
        self.check(len(got) == 1, "the drag saves the area", ", ".join(got))
        if got:
            self.expect.append((got[0], ref, (x0, y0, x1 - x0 + 1, y1 - y0 + 1)))
        time.sleep(1.5 * slow)
        self.point(*self.park)
        after = self.shot("after-area")
        self.check(differing(after.pixels, self.w, (0, 0, self.w, self.h - 80), ref.pixels, self.w, (0, 0),
                             skip=(self.park[0] - 40, self.park[1] - 40, self.park[0] + 40, self.park[1] + 40)) < 0.02,
                   "the screen is back after the drag")

        # Shift+PrintScreen, Escape: nothing saved, the file browser still open.
        before = len(self.saved())
        ref = self.shot("before-cancel")
        self.qmp.keys("shift", "print")
        time.sleep(1.5 * slow)
        self.qmp.keys("esc")
        time.sleep(2 * slow)
        back = self.shot("cancelled")
        self.check(len(self.saved()) == before, "Escape saves nothing")
        diff = differing(back.pixels, self.w, (0, 0, self.w, self.h - 80), ref.pixels, self.w, (0, 0),
                         skip=(self.park[0] - 40, self.park[1] - 40, self.park[0] + 40, self.park[1] + 40))
        self.check(diff < 0.02, "the screen is back and the file browser still open (Escape stayed with the selection)",
                   "%.1f%% differ" % (100 * diff))

        # Shift+PrintScreen, Enter: the whole frozen screen.
        before = len(self.saved())
        ref = self.shot("before-enter")
        self.qmp.keys("shift", "print")
        time.sleep(1.5 * slow)
        self.qmp.keys("ret")
        got = self.wait_saved(before)
        self.check(len(got) == 1, "Enter saves the whole frozen screen", ", ".join(got))
        if got:
            self.expect.append((got[0], ref, None))
        time.sleep(2)

    def files(self):
        listing = self.debugfs("ls -l /root/Pictures")
        print(listing.strip(), flush=True)
        skip = (self.park[0] - 40, self.park[1] - 40, self.park[0] + 40, self.park[1] + 40) if hasattr(self, "park") else None
        for path, ref, area in getattr(self, "expect", []):
            name = os.path.basename(path)
            try:
                w, h, rgb, opaque = decode_png(self.read_file(path))
            except Exception as e:  # noqa: BLE001
                self.check(False, "%s decodes" % name, str(e))
                continue
            if area is None:
                self.check((w, h) == (ref.width, ref.height), "%s is the screen's size" % name, "%dx%d" % (w, h))
                if (w, h) == (ref.width, ref.height):
                    d = differing(rgb, w, (0, 0, w, h), ref.pixels, ref.width, (0, 0), skip=skip)
                    self.check(d < 0.01, "%s matches the screen (no pointer)" % name, "%.2f%% differ" % (100 * d))
            else:
                ok = abs(w - area[2]) <= 3 and abs(h - area[3]) <= 3
                self.check(ok, "%s is the dragged area's size" % name, "%dx%d, dragged %dx%d" % (w, h, area[2], area[3]))
                if ok:
                    ww, hh = min(w, area[2]) - 4, min(h, area[3]) - 4
                    best = min(differing(rgb, w, (2, 2, ww, hh), ref.pixels, ref.width, (area[0] + 2 + dx, area[1] + 2 + dy))
                               for dx in (-1, 0, 1) for dy in (-1, 0, 1))
                    self.check(best < 0.01, "%s matches that part of the screen" % name, "%.2f%% differ" % (100 * best))
            self.check(opaque, "%s is opaque" % name)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--firmware", required=True)
    ap.add_argument("--code-name", default="edk2-x86_64-code.fd")
    ap.add_argument("--vars-name", default="edk2-i386-vars.fd")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--disk", required=True, help="an ext4 image (made empty by the caller)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--qmp-port", type=int, default=18431)
    ap.add_argument("--whpx", action="store_true")
    ap.add_argument("--gl", action="store_true")
    return Check(ap.parse_args()).run()


if __name__ == "__main__":
    sys.exit(main())
