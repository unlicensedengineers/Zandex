#!/usr/bin/env python3
"""The Terminal as an xterm, checked in QEMU.

Boots the system image (build/iboot.iso) on an ext4 root holding the scripts
of tools/terminal-check/t as /t and the curses demo of tools/ncurses-port,
opens the Terminal with Super+T and, over QMP like a user, runs them. What
they draw is read off screendumps by exact colours (direct and 256 colours,
the theme's, reverse, line drawing that joins from cell to cell, a cursor
move, the alternate screen and the first one back, a scroll region); what
they read is in the serial log, where the scripts write through /dev/console
(the bytes of the keys in both cursor key modes, Enter as CR, the cursor
position and attributes the terminal answers, TERM, the size); then the curses
demo in the window (its colours, its window's border, its keys by name, the
screen back when it ends) and a maximize (the new size reaches the shell).
Screendumps and the serial log go to --out. The emulator alone is checked on
the build machine: outside/iUserApps/terminal/test/compare.sh.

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

COMPOSITOR = r"\[graphics\.compositor\] "
# Aster Light (theme_aster.inc): terminal/bg, terminal/fg, terminal/0..15.
WHITE = (0xFF, 0xFF, 0xFF)
INK = (0x20, 0x23, 0x37)
THEME = [0x383a42, 0xe45649, 0x50a14f, 0xc18401, 0x0184bc, 0xa626a4, 0x0997b3, 0xa0a1a7,
         0x4f525d, 0xdf6c75, 0x3e953a, 0xb68300, 0x3d8fd9, 0xb05ac6, 0x2a9db0, 0x202337]
THEME = [((v >> 16) & 255, (v >> 8) & 255, v & 255) for v in THEME]
MARK = (10, 200, 30)
QCODES = {"/": "slash", " ": "spc", "-": "minus", ".": "dot"}


class Screen:
    """A P6 PPM from QEMU's screendump."""

    def __init__(self, path):
        with open(path, "rb") as f:
            data = f.read()
        parts = data.split(maxsplit=4)
        self.width, self.height = int(parts[1]), int(parts[2])
        self.pixels = parts[4][:self.width * self.height * 3]

    def at(self, x, y):
        if not (0 <= x < self.width and 0 <= y < self.height):
            return (-1, -1, -1)
        i = (y * self.width + x) * 3
        return tuple(self.pixels[i:i + 3])

    def box_of(self, rgb, box=None):
        """The bounding box of the pixels of exactly this colour inside `box`, or None."""
        x0, y0, x1, y1 = box or (0, 0, self.width, self.height)
        x0, y0, x1, y1 = max(0, x0), max(0, y0), min(self.width, x1), min(self.height, y1)
        needle = bytes(rgb)
        bx0, by0, bx1, by1 = x1, y1, -1, -1
        for y in range(y0, y1):
            row = self.pixels[(y * self.width + x0) * 3:(y * self.width + x1) * 3]
            first = last = -1
            i = row.find(needle)
            while i != -1:
                if i % 3 == 0:
                    if first < 0:
                        first = i // 3
                    last = i // 3
                i = row.find(needle, i + 1)
            if first >= 0:
                bx0, bx1 = min(bx0, x0 + first), max(bx1, x0 + last)
                by0, by1 = min(by0, y), max(by1, y)
        return None if bx1 < 0 else (bx0, by0, bx1 + 1, by1 + 1)

    def all_of(self, rgb, box):
        x0, y0, x1, y1 = box
        return all(self.at(x, y) == rgb for y in range(y0, y1) for x in range(x0, x1))


class Check:
    def __init__(self, args):
        self.args = args
        self.serial_path = os.path.join(args.out, "terminal.serial.log")
        self.passed = self.failed = 0
        self.shots = 0
        self.pointer = None
        self.origin = None      # the top left of cell (0, 0)
        self.cell = None        # (width, height)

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
        print("[terminal-check] %s: %s%s" % ("PASS" if ok else "FAIL", name, (" (%s)" % detail) if detail else ""),
              flush=True)
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        return ok

    def shot(self, name):
        self.shots += 1
        path = os.path.abspath(os.path.join(self.args.out, "terminal-%02d-%s.ppm" % (self.shots, name)))
        self.qmp.cmd("screendump", filename=path)
        return Screen(path)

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

    def click_at(self, x, y):
        self.point(x, y)
        for down in (True, False):
            self.qmp.button(down)
            time.sleep(0.1)
        time.sleep(0.8)

    def type_text(self, text):
        for ch in text:
            self.qmp.keys(QCODES.get(ch, ch))
            time.sleep(0.08)

    def run_script(self, name, marker, timeout=20):
        """Types /t/NAME and Enter; waits for the script's line in the log."""
        before = self.count(marker)
        self.type_text("/t/" + name)
        self.qmp.keys("ret")
        return self.wait_serial(marker, timeout, before + 1)

    def grid(self):
        """(columns, rows, cell width, cell height) of the last "[terminal] grid" line."""
        found = re.findall(r"\[terminal\] grid (\d+)x(\d+), cells (\d+)x(\d+)", self.serial())
        return tuple(int(v) for v in found[-1]) if found else None

    def cell_box(self, row, col, columns=1):
        x = self.origin[0] + col * self.cell[0]
        y = self.origin[1] + row * self.cell[1]
        return (x, y, x + columns * self.cell[0], y + self.cell[1])

    def cell_colour(self, img, row, col):
        """The colour at a cell's top left corner region (2 px in): its background."""
        box = self.cell_box(row, col)
        return img.at(box[0] + 2, box[1] + 2)

    def colours_are(self, img, wanted, name):
        wrong = ["%d,%d is #%02x%02x%02x, not #%02x%02x%02x" % ((r, c) + self.cell_colour(img, r, c) + rgb)
                 for (r, c), rgb in wanted if self.cell_colour(img, r, c) != rgb]
        return self.check(not wrong, name, "; ".join(wrong[:4]))

    # ---- the run -------------------------------------------------------------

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
               "-m", a.memory, "-smp", "2", "-display", "none", "-monitor", "none",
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
            self.check(self.wait_serial(COMPOSITOR + "ready", 180), "the desktop is up")
            time.sleep(3)
            self.drive()
            log = self.serial()
            self.check("User process crash" not in log and "Unknown Instruction" not in log, "nothing crashed")
        finally:
            try:
                self.qmp.cmd("quit")
            except Exception:
                pass
            try:
                qemu.wait(15)
            except Exception:
                qemu.kill()
        print("[terminal-check] SCORE pass=%d fail=%d" % (self.passed, self.failed), flush=True)
        return 0 if self.failed == 0 else 1

    def drive(self):
        screen_w = self.shot("desktop").width
        self.qmp.keys("meta_l", "t")
        if not self.check(self.wait_serial(r"title=Terminal", 30) and self.wait_serial(r"\[terminal\] grid", 10),
                          "Super+T opens the Terminal"):
            return
        # The compositor writes its line in pieces, and the terminal's own
        # may land inside it: only the part after the id is matched.
        self.wait_serial(r"x=-?\d+ y=-?\d+ w=\d+ h=\d+ title=Terminal", 10)
        found = re.findall(r"x=(-?\d+) y=(-?\d+) w=(\d+) h=(\d+) title=Terminal", self.serial())
        window = tuple(int(v) for v in found[-1])
        columns, rows, cell_w, cell_h = self.grid()
        self.point(screen_w - 6, 6)     # the pointer out of the way
        time.sleep(2)

        # ---- colours, lines, a cursor move ----
        if not self.check(self.run_script("colours", "TCHECK colours drawn"), "a script's line reaches the log"):
            return
        time.sleep(0.8)
        img = self.shot("colours")
        mark = img.box_of(MARK)
        if not self.check(mark is not None, "a direct colour is drawn exactly"):
            return
        self.origin = (mark[0], mark[1])
        self.cell = ((mark[2] - mark[0]) // 4, mark[3] - mark[1])
        self.check(self.cell == (cell_w, cell_h) and (mark[2] - mark[0]) % 4 == 0,
                   "four cells of it are four cells big", "%dx%d on screen, cells %dx%d" % (mark[2] - mark[0], mark[3] - mark[1], cell_w, cell_h))
        self.check(img.all_of(MARK, self.cell_box(0, 0, 4)), "and filled")
        self.colours_are(img, [((1, 0), (255, 0, 0)), ((1, 4), (0, 0, 255)), ((1, 8), (128, 128, 128))],
                         "the 256 colours: the cube and the greys")
        self.colours_are(img, [((2, 0), THEME[1]), ((2, 4), INK), ((2, 8), THEME[10]), ((2, 12), WHITE)],
                         "the theme's red, reverse video, a bright colour")
        line = img.box_of((200, 10, 10), self.cell_box(3, 0, 12))
        self.check(line is not None and line[2] - line[0] == 8 * self.cell[0] and line[3] - line[1] <= 2
                   and img.all_of((200, 10, 10), line),
                   "eight line-drawing characters make one unbroken line", str(line))
        bar = img.box_of((10, 10, 200), self.cell_box(4, 0)[:2] + self.cell_box(5, 0)[2:])
        self.check(bar is not None and bar[3] - bar[1] == 2 * self.cell[1] and img.all_of((10, 10, 200), bar),
                   "a vertical line joins the row below", str(bar))
        utf = img.box_of((10, 10, 200), self.cell_box(4, 3))
        self.check(utf is not None and utf[3] - utf[1] == self.cell[1], "the same character sent as UTF-8", str(utf))
        self.colours_are(img, [((9, 19), (1, 2, 250)), ((9, 20), (1, 2, 250)), ((9, 18), WHITE), ((9, 21), WHITE)],
                         "a cursor move puts text at row 10, column 20")

        # ---- the alternate screen ----
        self.type_text("/t/alt")
        self.qmp.keys("ret")
        if self.check(self.wait_serial("TCHECK alt on", 15), "a program takes the alternate screen"):
            time.sleep(1)
            img = self.shot("alt-on")
            self.colours_are(img, [((0, 0), (250, 120, 0)), ((0, 9), (250, 120, 0)), ((0, 12), WHITE), ((1, 0), WHITE)],
                             "which holds what it draws and nothing else")
            self.check(self.wait_serial("TCHECK alt off", 15), "and leaves it")
            time.sleep(1)
            img = self.shot("alt-off")
            self.colours_are(img, [((0, 0), MARK), ((0, 3), MARK), ((0, 4), WHITE)], "the first screen is back as it was")

        # ---- a scroll region ----
        if self.check(self.run_script("region", "TCHECK region done"), "a script with a scroll region ends"):
            time.sleep(0.8)
            img = self.shot("region")
            wanted = [((0, 0), (200, 200, 0)), ((1, 0), WHITE), ((6, 0), WHITE), ((7, 0), (0, 200, 200))]
            wanted += [((2 + i, 0), (120 + 20 * i, 0, 120 + 20 * i)) for i in range(4)]
            self.colours_are(img, wanted, "nine lines printed at its foot leave the last four inside, the rest untouched")

        # ---- keys ----
        self.type_text("/t/keys")
        self.qmp.keys("ret")
        time.sleep(2.5)
        presses = [(("up",), "application-up 1b4f41", "Up in application cursor mode sends ESC O A"),
                   (("up",), "normal-up 1b5b41", "and ESC [ A otherwise"),
                   (("home",), "home 1b5b48", "Home sends ESC [ H"),
                   (("ret",), "enter 0d", "Enter sends a carriage return"),
                   (("f2",), "f2 1b4f51", "F2 sends ESC O Q"),
                   (("shift", "up"), "shift-up 1b5b313b3241", "Shift+Up sends ESC [ 1 ; 2 A in either mode")]
        for keys, want, name in presses:
            self.qmp.keys(*keys)
            ok = self.wait_serial("TCHECK key " + want, 8)
            got = re.findall(r"TCHECK key (" + want.split()[0] + r" \w*)", self.serial())
            self.check(ok, name, "" if ok else "got %s" % (got[-1] if got else "nothing"))
            time.sleep(0.4)
        self.check(self.wait_serial("TCHECK keys done", 10), "the script ends")

        # ---- answers ----
        if self.check(self.run_script("report", "TCHECK report "), "the terminal answers what it is asked"):
            report = re.findall(r"TCHECK report (.*)", self.serial())[-1].strip()
            self.check("cursor=5;7 " in report, "the cursor position", report)
            self.check("attrs=?1;2 " in report, "its attributes")
            self.check("size=%dx%d " % (rows, columns) in report, "the size the window logged (%dx%d)" % (columns, rows), report)
            self.check("term=xterm-256color colorterm=truecolor" in report, "TERM and COLORTERM are set")

        # ---- a curses program ----
        self.type_text("/t/demo")
        self.qmp.keys("ret")
        if self.check(self.wait_serial(r"NCDEMO ready rows=%d cols=%d colours=256" % (rows, columns), 20),
                      "a curses program starts with the window's size and 256 colours",
                      (re.findall(r"NCDEMO ready.*", self.serial()) or ["no line"])[-1]):
            time.sleep(1.5)
            img = self.shot("demo")
            self.colours_are(img, [((0, 0), INK), ((0, columns - 1), INK), ((1, 0), WHITE)], "its title bar in reverse video spans the width")
            self.colours_are(img, [((4, 2 + (c - 1) * 9), THEME[c]) for c in range(1, 8)], "its seven colour pairs")
            self.colours_are(img, [((5, 2 + c * 3 + 1), THEME[c]) for c in range(16)], "all sixteen colours as backgrounds")
            # "UTF-8: café ✓ → ·" from column 2: the check mark at 14, the arrow at 16.
            inked = [sum(1 for y in range(box[1], box[3]) for x in range(box[0], box[2]) if img.at(x, y) != WHITE)
                     for box in (self.cell_box(7, c) for c in (12, 13, 14, 15, 16, 17, 18))]
            self.check(inked[0] and inked[2] >= 6 and inked[4] >= 6 and inked[6] and not (inked[1] or inked[3] or inked[5]),
                       "curses writes characters beyond Latin-1 (a check mark, an arrow)", "inked pixels from column 12: %s" % inked)
            x = self.origin[0] + 2 * self.cell[0] + (self.cell[0] - 1) // 2
            border = (x, self.cell_box(11, 2)[1], x + 1, self.cell_box(17, 2)[1])
            self.check(img.all_of(INK, border), "its window's left border is one unbroken line")
            for keys, name in ((("up",), "UP"), (("home",), "HOME"), (("f2",), "F2"), (("pgdn",), "PGDN"), (("s",), "'s'")):
                before = self.count("NCKEY ")
                self.qmp.keys(*keys)
                self.wait_serial("NCKEY ", 8, before + 1)
                got = (re.findall(r"NCKEY (.*)", self.serial()) or ["nothing"])[-1].strip()
                self.check(got == name, "curses reads %s" % name, "" if got == name else "got %s" % got)
                time.sleep(0.3)
            self.shot("demo-keys")
            self.qmp.keys("q")
            self.check(self.wait_serial("NCDEMO done keys=5", 10) and self.wait_serial("TCHECK demo exit=0", 10), "q ends it")
            time.sleep(1)
            img = self.shot("demo-over")
            self.colours_are(img, [((0, 0), MARK), ((0, columns - 1), WHITE), ((4, 2), WHITE)], "and the shell's screen is back")

        # ---- characters beyond ASCII ----
        if self.check(self.run_script("unicode", "TCHECK libc ", 30), "a script with characters beyond ASCII ends"):
            line = re.findall(r"TCHECK unicode (.*)", self.serial())[-1].strip()
            self.check("wide=1;6 " in line, "two Chinese characters take four cells", line)
            self.check("mark=2;4 " in line, "a combining mark takes none", line)
            self.check("emoji=3;6 " in line, "two emoji take four cells", line)
            self.check(line.endswith("narrow=4;6"), "a check mark, an arrow, Greek and Cyrillic take one each", line)
            libc = re.findall(r"TCHECK libc (.*)", self.serial())[-1].strip()
            self.check(" fail=0" in libc + " " and "pass=0" not in libc, "the C library knows them (classes, case, widths)", libc)
            time.sleep(1)
            img = self.shot("unicode")

            def ink(row, columns):
                """(inked pixels, inked pixels in the middle third) of the blue glyph in a row's first cells."""
                x0, y0, x1, y1 = self.cell_box(row, 0, columns)
                blue = [(x, y) for y in range(y0, y1) for x in range(x0, x1 + 3)
                        if img.at(x, y)[2] > img.at(x, y)[0] + 50 and img.at(x, y)[2] > img.at(x, y)[1] + 50]
                third_x, third_y = (x1 - x0) / 3.0, (y1 - y0) / 3.0
                middle = [p for p in blue if x0 + third_x <= p[0] < x1 - third_x and y0 + third_y <= p[1] < y1 - third_y]
                return len(blue), len(middle)

            for row, columns, name in ((5, 2, "a Chinese character"), (6, 1, "a check mark"), (7, 2, "an emoji")):
                total, middle = ink(row, columns)
                self.check(total >= 12 and middle >= 3, "%s is drawn from a fallback font" % name,
                           "%d inked pixels, %d in the middle" % (total, middle))
            x0, y0, x1, y1 = self.cell_box(8, 0)
            total, _ = ink(8, 1)
            centre = img.at((x0 + x1) // 2, (y0 + y1) // 2)
            self.check(total >= 10 and centre == WHITE, "a character no font has is a box", "%d inked pixels, centre %s" % (total, centre))

        # ---- a new size ----
        x, y, w, _h = window
        grids = self.count(r"\[terminal\] grid")
        self.click_at(x + w - 46 - 23, y + 20)      # the maximize control
        if self.check(self.wait_serial(r"\[terminal\] grid", 10, grids + 1), "maximizing gives the terminal a new grid"):
            columns2, rows2, _, _ = self.grid()
            self.check(columns2 > columns and rows2 > rows, "a bigger one", "%dx%d then %dx%d" % (columns, rows, columns2, rows2))
            time.sleep(1.5)
            self.point(screen_w - 6, 6)
            self.run_script("report", "TCHECK report ")
            report = re.findall(r"TCHECK report (.*)", self.serial())[-1].strip()
            self.check("size=%dx%d " % (rows2, columns2) in report, "which the shell sees", report)
            self.shot("maximized")

        # ---- the same characters in the editor ----
        self.run_script("notepad", "TCHECK notepad started")
        if self.check(self.wait_serial(r"title=Notepad", 20), "Notepad opens a UTF-8 file from the terminal"):
            time.sleep(3)
            self.shot("notepad")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--firmware", required=True, help="the folder with the OVMF files")
    ap.add_argument("--code-name", default="edk2-x86_64-code.fd")
    ap.add_argument("--vars-name", default="edk2-i386-vars.fd")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--disk", required=True, help="an ext4 root with /t (tools/run-terminal-check.sh makes it)")
    ap.add_argument("--out", required=True)
    ap.add_argument("--memory", default="1536M")
    ap.add_argument("--qmp-port", type=int, default=18448)
    ap.add_argument("--whpx", action="store_true")
    sys.exit(Check(ap.parse_args()).run())


if __name__ == "__main__":
    main()
