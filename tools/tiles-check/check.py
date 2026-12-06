#!/usr/bin/env python3
"""Tiles (outside/iUserApps/tiles), played in QEMU.

Boots the system image (build/iboot.iso, live: no disk), starts Tiles from the
start menu and plays it over QMP. The board is read off screendumps (each
cell's colour says which tile it holds) and every move is compared with a
model of the rules here: the tiles where the move puts them plus one new 2 or
4 on a cell that was free. Then Undo, a drag on the board, the 5 x 5 board and
back (the 4 x 4 game is kept), N with its question, closing and starting again
(the game is still there), and random moves until no move is left.
Screendumps and the serial log go to --out.

  python check.py --qemu QEMU.exe --firmware DIR --iso ISO --out OUT_DIR [--whpx]
"""
import argparse
import os
import random
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "netsurf-suite"))
from drive import Qmp  # noqa: E402

COMPOSITOR = r"\[graphics\.compositor\] "
NEW_GAME = r"\[tiles\] new game 4x4"
# Aster Light (theme_aster.inc): tiles/board, tiles/cell, tiles/low, tiles/high.
BOARD = (0xEA, 0xEC, 0xF5)
CELL = (0xF6, 0xF7, 0xFB)
LOW = (0xEA, 0xE5, 0xFF)
HIGH = (0x62, 0x49, 0xD8)
TOP_LEVEL = 11
TITLE_BAR, TOOLBAR = 40, 48
KEYS = {"L": "left", "R": "right", "U": "up", "D": "down"}


def face(level):
    """A tile's colour (BoardView::paint_tile)."""
    alpha = (level - 1) * 255 // (TOP_LEVEL - 1)
    return tuple(l + (h - l) * alpha // 255 for l, h in zip(LOW, HIGH))


def slide(cells, n, direction):
    """The rules (game.hpp's slide) on a list of n*n levels: the new list."""
    out = [0] * (n * n)
    for line in range(n):
        if direction == "L":
            index = [line * n + s for s in range(n)]
        elif direction == "R":
            index = [line * n + (n - 1 - s) for s in range(n)]
        elif direction == "U":
            index = [s * n + line for s in range(n)]
        else:
            index = [(n - 1 - s) * n + line for s in range(n)]
        row = [cells[i] for i in index if cells[i]]
        joined = []
        i = 0
        while i < len(row):
            if i + 1 < len(row) and row[i] == row[i + 1]:
                joined.append(row[i] + 1)
                i += 2
            else:
                joined.append(row[i])
                i += 1
        for step, level in enumerate(joined):
            out[index[step]] = level
    return out


def follows(before, after, n, direction):
    """Whether `after` is `before` moved `direction`, with its one new tile. (ok, why not)"""
    want = slide(before, n, direction)
    if want == before:
        return (after == before), "nothing could move, yet the board changed"
    new = [i for i in range(n * n) if after[i] != want[i]]
    if len(new) != 1:
        return False, "%d cells differ from the move's result" % len(new)
    if want[new[0]] != 0 or after[new[0]] not in (1, 2):
        return False, "the new tile is %d on a cell holding %d" % (after[new[0]], want[new[0]])
    return True, ""


class Screen:
    """A P6 PPM from QEMU's screendump."""

    def __init__(self, path):
        with open(path, "rb") as f:
            data = f.read()
        parts = data.split(maxsplit=4)
        self.width, self.height = int(parts[1]), int(parts[2])
        self.pixels = parts[4][:self.width * self.height * 3]

    def at(self, x, y):
        i = (y * self.width + x) * 3
        return tuple(self.pixels[i:i + 3])

    def box_of(self, rgb, box):
        """The bounding box of the pixels of exactly this colour inside `box`, or None."""
        x0, y0, x1, y1 = box
        needle = bytes(rgb)
        bx0, by0, bx1, by1 = x1, y1, -1, -1
        for y in range(max(0, y0), min(self.height, y1)):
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


class Check:
    def __init__(self, args):
        self.args = args
        self.serial_path = os.path.join(args.out, "tiles.serial.log")
        self.passed = self.failed = 0
        self.shots = 0
        self.pointer = None
        self.window = None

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
        print("[tiles-check] %s: %s%s" % ("PASS" if ok else "FAIL", name, (" (%s)" % detail) if detail else ""),
              flush=True)
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        return ok

    def shot(self, name):
        self.shots += 1
        path = os.path.abspath(os.path.join(self.args.out, "tiles-%02d-%s.ppm" % (self.shots, name)))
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

    def park(self):
        """The pointer out of the window, so no screendump has it over a cell."""
        self.point(self.screen_w - 6, 6)

    def type_text(self, text):
        for ch in text:
            self.qmp.keys(ch)
            time.sleep(0.08)

    # ---- the window --------------------------------------------------------

    def find_window(self):
        # Without the id: the compositor writes its line in pieces, and the
        # game's own "[tiles] new game" line may land inside it.
        found = re.findall(r"x=(-?\d+) y=(-?\d+) w=(\d+) h=(\d+) title=Tiles", self.serial())
        if not found:
            return False
        x, y, w, h = (int(v) for v in found[-1])
        self.window = (x, y, w, h)
        return True

    def read_board(self, name, n):
        """The levels on screen (row by row), or None with the reason."""
        img = self.shot(name)
        x, y, w, h = self.window
        area = (x, y + TITLE_BAR + TOOLBAR + 4, x + w + 2, min(img.height, y + h + TITLE_BAR + 4))
        box = img.box_of(BOARD, area)
        if not box:
            return None, "no board on screen"
        side = box[2] - box[0]
        if abs(side - (box[3] - box[1])) > 1 or side < 150:
            return None, "the board is %dx%d" % (side, box[3] - box[1])
        gap = max(6, min(14, side // 40))
        cell = (side - gap * (n + 1)) // n
        cells = []
        faces = [face(level) for level in range(1, TOP_LEVEL + 1)]
        for row in range(n):
            for column in range(n):
                px = box[0] + gap + column * (cell + gap) + cell // 7
                py = box[1] + gap + row * (cell + gap) + cell // 7
                rgb = img.at(px, py)
                if max(abs(a - b) for a, b in zip(rgb, CELL)) <= 1:
                    cells.append(0)
                    continue
                distance, level = min((max(abs(a - b) for a, b in zip(rgb, f)), i + 1) for i, f in enumerate(faces))
                if distance > 4:
                    return None, "cell %d,%d is #%02x%02x%02x, no tile's colour" % ((row, column) + rgb)
                cells.append(level)
        self.board_box = box
        return cells, ""

    def press(self, direction):
        self.qmp.keys(KEYS[direction])
        time.sleep(0.6)     # the slide and the pop are 200 ms

    def play(self, board, n, directions, label):
        """Presses each direction, reading the board after it. (the last board, moves that agreed, moves that changed it)"""
        agreed = changed = 0
        for i, direction in enumerate(directions):
            self.press(direction)
            after, why = self.read_board("%s-%d-%s" % (label, i, direction), n)
            if after is None:
                self.check(False, "%s: the board after %s" % (label, direction), why)
                return board, agreed, changed
            ok, why = follows(board, after, n, direction)
            if ok:
                agreed += 1
            else:
                print("[tiles-check] %s move %d (%s): %s; %s -> %s" % (label, i, direction, why, board, after), flush=True)
            if after != board:
                changed += 1
                self.previous = board
            board = after
        return board, agreed, changed

    def launch(self):
        self.qmp.keys("ctrl", "esc")
        time.sleep(1.5)
        self.type_text("tiles")
        time.sleep(1)
        self.qmp.keys("ret")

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
        print("[tiles-check] SCORE pass=%d fail=%d" % (self.passed, self.failed), flush=True)
        return 0 if self.failed == 0 else 1

    def drive(self):
        self.screen_w = self.shot("desktop").width
        self.launch()
        self.check(self.wait_serial(COMPOSITOR + "start: launched Tiles", 15), "the start menu finds Tiles and starts it")
        if not self.check(self.wait_serial(r"title=Tiles", 30) and self.find_window(), "its window opens"):
            return
        self.park()
        time.sleep(1.5)

        board, why = self.read_board("new", 4)
        if not self.check(board is not None, "the board is drawn", why):
            return
        tiles = [level for level in board if level]
        # "[tiles] new game 4x4" lines so far: none must come but for a game the player starts.
        games = self.count(NEW_GAME)
        self.check(len(tiles) == 2 and all(level in (1, 2) for level in tiles), "two small tiles to start with", str(board))

        # Moves by the arrow keys and W/A/S/D's twins, each against the model.
        self.previous = board
        order = "LDRULDLDRDLURDLD"
        board, agreed, changed = self.play(board, 4, order, "keys")
        self.check(agreed == len(order), "every move puts the tiles where the rules do, plus one new tile",
                   "%d of %d" % (agreed, len(order)))
        self.check(changed >= 6, "the moves changed the board", "%d of %d" % (changed, len(order)))
        self.check(any(level >= 3 for level in board) or sum(1 for level in board if level) < len(order),
                   "tiles joined", str(board))

        # Undo gives the board before the last move that changed it.
        self.qmp.keys("ctrl", "z")
        time.sleep(0.6)
        undone, why = self.read_board("undo", 4)
        self.check(undone == self.previous, "Ctrl+Z takes the last move back", why or "%s, wanted %s" % (undone, self.previous))
        board = undone if undone is not None else board

        # A drag on the board is a move.
        direction = next((d for d in "LURD" if slide(board, 4, d) != board), "L")
        dx, dy = {"L": (-90, 0), "R": (90, 0), "U": (0, -90), "D": (0, 90)}[direction]
        bx0, by0, bx1, by1 = self.board_box
        self.point((bx0 + bx1) // 2, (by0 + by1) // 2)
        self.qmp.button(True)
        time.sleep(0.15)
        self.steps(dx, dy)
        self.pointer = (self.pointer[0] + dx, self.pointer[1] + dy)
        time.sleep(0.15)
        self.qmp.button(False)
        self.park()
        time.sleep(0.6)
        dragged, why = self.read_board("drag", 4)
        ok, reason = follows(board, dragged, 4, direction) if dragged is not None else (False, why)
        self.check(ok and dragged != board, "a drag on the board moves the tiles", reason)
        board = dragged if dragged is not None else board
        four = board

        # The other board: 5 x 5 from the toolbar's list, then back.
        x, y, w, h = self.window
        select = (x + w - 56, y + TITLE_BAR + TOOLBAR // 2)
        self.click_at(*select)
        self.qmp.keys("down")
        time.sleep(0.3)
        self.qmp.keys("ret")
        self.park()
        time.sleep(1)
        five, why = self.read_board("five", 5)
        self.check(five is not None and sum(1 for level in five if level) == 2, "choosing 5 x 5 gives that board with two tiles", why or str(five))
        if five is not None:
            five, agreed, _ = self.play(five, 5, "LDRU", "five")
            self.check(agreed == 4, "moves on the 5 x 5 board follow the rules", "%d of 4" % agreed)
        self.click_at(*select)
        self.qmp.keys("up")
        time.sleep(0.3)
        self.qmp.keys("ret")
        self.park()
        time.sleep(1)
        back, why = self.read_board("four-again", 4)
        self.check(back == four and self.count(NEW_GAME) == games,
                   "back at 4 x 4 the game is as it was left", why or "%s, wanted %s" % (back, four))

        # Closing the window and starting again keeps the game too.
        self.click_at(x + w - 22, y + TITLE_BAR // 2)
        time.sleep(2)
        opened = self.count(r"title=Tiles")
        self.launch()
        if self.check(self.wait_serial(r"title=Tiles", 30, opened + 1) and self.find_window(), "Tiles starts again"):
            self.park()
            time.sleep(2)
            again, why = self.read_board("reopened", 4)
            self.check(again == four and self.count(NEW_GAME) == games,
                       "the game is still there after closing", why or "%s, wanted %s" % (again, four))

        # N asks before it drops a game; Enter is "New game".
        self.qmp.keys("n")
        time.sleep(1.5)
        asked = self.shot("question")
        self.check(self.count(NEW_GAME) == games and asked.box_of(BOARD, self.board_box) is None,
                   "N asks first (a sheet dims the board, the game is still there)")
        self.qmp.keys("ret")
        self.check(self.wait_serial(NEW_GAME, 10, games + 1), "Enter starts the new game")
        time.sleep(1)
        fresh, why = self.read_board("fresh", 4)
        self.check(fresh is not None and sum(1 for level in fresh if level) == 2, "the new game has two tiles", why or str(fresh))

        # Random moves until none is left.
        rng = random.Random(1204)
        for i in range(1500):
            self.qmp.keys(KEYS[rng.choice("LDRU")])
            time.sleep(0.07)
            if i % 25 == 24 and self.count(r"\[tiles\] no moves left"):
                break
        over = self.wait_serial(r"\[tiles\] no moves left: score \d+, \d+ moves", 5)
        self.check(over, "random moves end the game", (re.findall(r"\[tiles\] no moves left[^\r\n]*", self.serial()) or ["never"])[-1])
        time.sleep(1)
        self.shot("over")
        if over:
            self.qmp.keys("ret")
            self.check(self.wait_serial(NEW_GAME, 10, games + 2), "its sheet's New game starts again")
            time.sleep(1)
            self.shot("after")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--firmware", required=True)
    ap.add_argument("--code-name", default="edk2-x86_64-code.fd")
    ap.add_argument("--vars-name", default="edk2-i386-vars.fd")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--qmp-port", type=int, default=18447)
    ap.add_argument("--memory", default="1536M")
    ap.add_argument("--whpx", action="store_true")
    return Check(ap.parse_args()).run()


if __name__ == "__main__":
    sys.exit(main())
