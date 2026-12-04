#!/usr/bin/env python3
"""The Settings app (plans/settings-app.md), checked in QEMU.

Boots the system image (build/iboot.iso) with an HDA codec on an empty ext4
root disk and, over QMP like a user: opens Settings from the start menu (it
opens on Home); searches "dns" and lands on Ethernet; searches "volume",
lands on Sound and drags the volume slider (audio-manager's master volume
follows); picks the presentation backend with the keyboard (Tab to the
select, Enter, Down, Enter: /display.cfg is written); picks Dark mode
(~/.config/theme.json) and the Blue accent, which Settings, the desktop and a terminal opened
before follow at once; sets a name server by hand on Ethernet (Edit,
Manual, the address, Save: /network.cfg); clicks a category in the nav pane;
and opens Settings a second time from the start menu, which brings the one
window forward. Then it reads the files off the disk with debugfs.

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

QCODES = {" ": ("spc",), ".": ("dot",), "/": ("slash",), "-": ("minus",), ",": ("comma",)}

# Settings' geometry (settings/src/main.cpp): nav 280 wide, header 92 high,
# the column at most 880 wide, centred in the rest with 32 px or more aside.
NAV_W, HEADER_H = 280, 92


def pixel(img, x, y):
    i = (y * img.width + x) * 3
    return tuple(img.pixels[i:i + 3])


def luma(img, x, y):
    r, g, b = pixel(img, x, y)
    return (299 * r + 587 * g + 114 * b) // 1000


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
        self.serial_path = os.path.join(args.out, "settings.serial.log")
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
        print("[settings] %s: %s%s" % ("PASS" if ok else "FAIL", name, (" (%s)" % detail) if detail else ""), flush=True)
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        return ok

    def shot(self, name):
        self.shots += 1
        return self.qmp.screendump(os.path.abspath(os.path.join(self.args.out, "settings-%02d-%s.ppm" % (self.shots, name))))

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

    def button(self, down):
        self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": down, "button": "left"}}])
        time.sleep(0.08)

    def click_at(self, x, y):
        self.point(x, y)
        self.button(True)
        self.button(False)
        time.sleep(0.8)

    def type_text(self, text):
        for ch in text:
            keys = (ch.lower(),) if ch.isalnum() else QCODES[ch]
            self.qmp.keys(*keys)
            time.sleep(0.08)

    def keys(self, *names, wait=0.3):
        for name in names:
            self.qmp.keys(name)
            time.sleep(wait)

    def search(self, text, page, n=1):
        self.qmp.keys("ctrl", "f")
        time.sleep(0.4)
        self.type_text(text)
        time.sleep(0.8)
        self.keys("ret")
        return self.wait_serial(r"\[settings\] page %s\n" % re.escape(page), 10, n)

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
               "-audiodev", "none,id=snd0", "-device", "ich9-intel-hda", "-device", "hda-output,audiodev=snd0",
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
            time.sleep(4)   # ext4 commits within a second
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
        print("[settings] SCORE pass=%d fail=%d" % (self.passed, self.failed), flush=True)
        return 0 if self.failed == 0 else 1

    def drive(self):
        desktop = self.shot("desktop")
        # From the start menu.
        self.keys("meta_l", wait=1)
        self.type_text("settings")
        time.sleep(1)
        self.keys("ret")
        self.check(self.wait_serial(r"\[settings\] page home\n", 30), "Settings opens from the start menu, on Home")
        m = None
        # (other programs' lines can land inside the compositor's)
        if self.wait_serial(r"x=-?\d+ y=-?\d+ w=\d+ h=\d+ title=Settings", 10):
            m = re.search(r"x=(-?\d+) y=(-?\d+) w=(\d+) h=(\d+) title=Settings", self.serial())
        if not self.check(m is not None, "its window is placed"):
            return
        wx, wy, ww, wh = (int(v) for v in m.groups())
        ox, oy = wx + 1, wy + 40          # the content's origin on the screen
        view_w = ww - NAV_W
        col_w = min(880, view_w - 64)
        col_x = (view_w - col_w) // 2
        time.sleep(2)
        home = self.shot("home")
        frac = differing(desktop, home, (ox + 20, oy + 20, ox + ww - 20, oy + min(wh, 400) - 20))
        self.check(frac > 0.3, "Home is drawn", "%.0f%% changed" % (100 * frac))

        # Search: "dns" lands on Ethernet.
        self.check(self.search("dns", "ethernet"), "searching \"dns\" opens Ethernet")
        time.sleep(1)
        self.shot("ethernet")

        # Search: "volume" lands on Sound; the slider sets the master volume.
        self.check(self.search("volume", "sound"), "searching \"volume\" opens Sound")
        time.sleep(1.5)
        self.shot("sound")
        slider_w = 220 if col_w > 700 else 140
        slider_x = ox + NAV_W + col_x + col_w - 20 - 104 - 64 - slider_w
        slider_y = oy + HEADER_H + 8 + 32 + 16
        # The value under a point (ui::Slider: the 18 px thumb's centre runs
        # from 9 px in to 9 px before the end).
        def at(value):
            return slider_x + 9 + (slider_w - 18) * value // 100

        def near(value):
            return r"master (%s)%%" % "|".join(str(v) for v in (value - 1, value, value + 1))
        self.click_at(at(80), slider_y)
        self.check(self.wait_serial(near(80), 10), "a click on the slider sets the volume to 80%",
                   (re.findall(r"master \d+%", self.serial()) or ["no master line"])[-1])
        self.click_at(at(30), slider_y)
        self.check(self.wait_serial(near(30), 10), "and to 30%",
                   (re.findall(r"master \d+%", self.serial()) or ["no master line"])[-1])

        # The presentation backend, by keyboard: Tab to the select (back,
        # breadcrumb, then the page's first control), Enter, Down x2, Enter.
        self.check(self.search("presentation", "display"), "searching \"presentation\" opens Display")
        time.sleep(1)
        self.keys("tab", "tab", "tab")
        self.keys("ret", wait=0.6)
        self.shot("display-list")
        self.keys("down", "down", "ret", wait=0.5)
        self.check(self.wait_serial(r"\[settings\] page display \(rebuilt\)", 10), "choosing Page flip rebuilds the page")

        # A terminal open before the switch, with text on its screen: it must
        # follow too. Then Settings again (the start menu brings it forward).
        self.qmp.keys("meta_l", "t")
        term = None
        if self.wait_serial(r"x=-?\d+ y=-?\d+ w=\d+ h=\d+ title=Terminal", 20):
            term = re.search(r"x=(-?\d+) y=(-?\d+) w=(\d+) h=(\d+) title=Terminal", self.serial())
        self.check(term is not None, "a terminal opens")
        time.sleep(3)
        self.type_text("echo hi")
        self.keys("ret", wait=1.5)
        term_light = self.shot("terminal")
        self.keys("meta_l", wait=1)
        self.type_text("settings")
        time.sleep(1)
        self.keys("ret")
        self.check(self.wait_serial(r"settings: brought forward", 10), "Settings comes forward again")
        time.sleep(1)

        # Dark mode.
        self.check(self.search("dark", "colors"), "searching \"dark\" opens Colors")
        time.sleep(1)
        self.keys("tab", "tab", "tab", "down")
        self.check(self.wait_serial(r"\[settings\] page colors \(rebuilt\)", 10), "Down on the mode chooses Dark")
        # Live: the desktop reads the theme again and tells every window.
        told = self.wait_serial(r"\[graphics\.compositor\] theme: Aster dark violet, told [1-9]\d* windows", 10)
        self.check(told, "the desktop switches to dark and tells the windows",
                   (re.findall(r"theme: [^\n]*", self.serial()) or ["no theme line"])[-1])
        time.sleep(2)
        colors = self.shot("colors")

        nav = (ox + 24, oy + wh - 80)            # the nav pane below the categories
        title = (wx + ww // 2, wy + 20)            # the window's title bar (the compositor's)
        bar = (420, home.height - 12 - 26)         # the taskbar, between the wordmark and the tiles
        for name, (x, y) in (("Settings' nav pane", nav), ("its title bar", title), ("the taskbar", bar)):
            before, after = luma(home, x, y), luma(colors, x, y)
            self.check(before > 170 and after < 90, "%s turns dark without a restart" % name,
                       "luma %d -> %d at %d,%d" % (before, after, x, y))

        # The terminal (under Settings: its taskbar tile brings it up) turned
        # dark too, the text already on its screen with it.
        if term is not None:
            self.click_at(520, home.height - 12 - 26)
            time.sleep(1.5)
            tx, ty, tw, th = (int(v) for v in term.groups())
            term_dark = self.shot("terminal-dark")
            bx, by = tx + tw - 40, ty + th - 40
            before, after = luma(term_light, bx, by), luma(term_dark, bx, by)
            self.check(before > 170 and after < 90, "the terminal's background turns dark",
                       "luma %d -> %d at %d,%d" % (before, after, bx, by))
            box = (tx + 8, ty + 44, tx + min(tw, 400), ty + 110)

            def extreme(img, pick):
                return pick(luma(img, x, y) for y in range(box[1], box[3]) for x in range(box[0], box[2]))
            self.check(extreme(term_light, min) < 90 and extreme(term_dark, max) > 170, "and its text turns light",
                       "darkest %d before, brightest %d after" % (extreme(term_light, min), extreme(term_dark, max)))
            self.keys("meta_l", wait=1)
            self.type_text("settings")
            time.sleep(1)
            self.keys("ret")
            self.check(self.wait_serial(r"settings: brought forward", 10, 2), "and Settings comes forward again")
            time.sleep(1)

        # The accent: the swatches (back, crumb, the mode, then them), Right
        # picks the second, Blue; the start button takes it at once.
        self.check(self.search("accent", "colors", 2), "searching \"accent\" opens Colors")
        time.sleep(1)
        self.keys("tab", "tab", "tab", "tab", "right")
        told = self.wait_serial(r"\[graphics\.compositor\] theme: Aster dark blue, told [1-9]\d* windows", 10)
        self.check(told, "Right on the swatches picks Blue, live",
                   (re.findall(r"theme: [^\n]*", self.serial()) or ["no theme line"])[-1])
        time.sleep(2)
        blue = self.shot("accent-blue")
        start = (24, home.height - 12 - 26)   # the start button, left of its mark
        r, g, b = pixel(blue, *start)
        self.check(abs(r - 0x9f) < 24 and abs(g - 0xb8) < 24 and abs(b - 0xff) < 24, "the start button turns blue",
                   "#%02x%02x%02x at %d,%d (dark blue is #9fb8ff)" % (r, g, b, start[0], start[1]))

        # A name server by hand: Ethernet's DNS Edit, Manual, the address, Save.
        self.check(self.search("name server", "ethernet", 2), "searching \"name server\" opens Ethernet")
        time.sleep(1)
        rebuilt = self.count(r"\[settings\] page ethernet \(rebuilt\)")
        # back, crumb, Copy details, IP Edit, Renew, DNS Edit
        self.keys("tab", "tab", "tab", "tab", "tab", "tab", "ret")
        ok = self.wait_serial(r"\[settings\] page ethernet \(rebuilt\)", 10, rebuilt + 1)
        # back, crumb, Copy details, IP Edit, Renew, DNS Cancel, the select
        self.keys("tab", "tab", "tab", "tab", "tab", "tab", "tab", "down")
        ok = ok and self.wait_serial(r"\[settings\] page ethernet \(rebuilt\)", 10, rebuilt + 2)
        self.keys("tab", "tab", "tab", "tab", "tab", "tab", "tab", "tab")
        self.type_text("1.1.1.1")
        time.sleep(0.5)
        self.shot("dns-form")
        self.keys("tab", "ret")
        ok = ok and self.wait_serial(r"\[settings\] page ethernet \(rebuilt\)", 10, rebuilt + 3)
        self.check(ok, "Edit, Manual, an address and Save on DNS servers")
        time.sleep(1)
        self.shot("dns-saved")

        # The nav pane: Network & internet (the fourth category).
        self.click_at(ox + 140, oy + 124 + 3 * 40 + 18)
        self.check(self.wait_serial(r"\[settings\] page network\n", 10), "a click on Network & internet in the nav pane")
        time.sleep(1)
        self.shot("network")

        # A second launch brings the one window forward.
        self.keys("meta_l", wait=1)
        self.type_text("settings")
        time.sleep(1)
        self.keys("ret")
        self.check(self.wait_serial(r"settings: brought forward", 10, 3 if term else 2),
                   "a second launch brings Settings forward")
        time.sleep(2)
        self.check(self.count(r"title=Settings\n") == 1, "and opens no second window",
                   "%d windows" % self.count(r"title=Settings\n"))
        self.check("User process crash" not in self.serial() and "Unknown Instruction" not in self.serial(),
                   "no program crashed")
        self.keys("ctrl", "w")   # (sync before the files are read)
        time.sleep(1)

    def files(self):
        cfg = self.debugfs("cat /display.cfg").strip()
        self.check(cfg == "flip", "/display.cfg says flip", repr(cfg))
        theme = self.debugfs("cat /root/.config/theme.json")
        self.check('"mode": "dark"' in theme and '"accent": "blue"' in theme, "~/.config/theme.json says dark and blue", repr(theme.strip()))
        network = self.debugfs("cat /network.cfg").strip()
        self.check(network == "dns 1.1.1.1", "/network.cfg says dns 1.1.1.1", repr(network))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--firmware", required=True)
    ap.add_argument("--code-name", default="edk2-x86_64-code.fd")
    ap.add_argument("--vars-name", default="edk2-i386-vars.fd")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--disk", required=True, help="an empty ext4 image")
    ap.add_argument("--out", required=True)
    ap.add_argument("--qmp-port", type=int, default=18453)
    ap.add_argument("--whpx", action="store_true")
    return Check(ap.parse_args()).run()


if __name__ == "__main__":
    sys.exit(main())
