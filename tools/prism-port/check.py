#!/usr/bin/env python3
"""Prism Launcher on Zandex, checked in QEMU (tools/run-prism-check.sh).

Boots the desktop with a disk whose /autorun.sh runs prismlauncher; Prism's log
lines that matter come through the serial log as "PRISMCHECK log: ...". So far:
it starts on the zandex platform and draws its first-run window.

  python3 check.py --iso ISO --disk DISK --out OUT_DIR
"""
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "sdl-port"))
from check import Check, main_args  # noqa: E402


class PrismCheck(Check):
    name = "prism-check"
    memory = "6G" if os.environ.get("PRISM_LAUNCH") else "4G"
    smp = "4" if os.environ.get("PRISM_LAUNCH") else "2"

    def key(self, *names):
        self.qmp.cmd("send-key", keys=[{"type": "qcode", "data": n} for n in names])

    def launch_game(self, version):
        """Step 4: Prism set up, an instance of VERSION, started with --launch.
        Its wizard is down to the account page (Alt+F, Finish); without an
        account Prism offers the demo: "No Accounts" (Alt+N, No), "Play
        demo?" (Tab to Play Demo, Space), the player's name (Enter)."""
        time.sleep(int(os.environ.get("PRISM_SETTLE", "40")))
        self.shot("wizard")
        self.key("alt", "f")
        a = self.wait_serial(r"title=No Accounts", 300)
        if not self.check(bool(a), "the launch asks for an account (No Accounts)", ""):
            self.shot("no-accounts")
            print(self.serial()[-4000:])
            return
        time.sleep(4)
        self.key("alt", "n")
        d = self.wait_serial(r"title=Play demo\?", 120)
        if not self.check(bool(d), "it offers the demo (Play demo?)", ""):
            self.shot("no-demo")
            return
        time.sleep(4)
        self.key("tab")
        time.sleep(1)
        self.shot("play-demo")
        self.key("spc")
        time.sleep(8)
        self.shot("name")
        self.key("ret")
        lwjgl = "3.3.3" if version.startswith("1.") else "3.4.3"
        t0 = time.time()
        # (Prism opens its console window when the game fails.)
        b = self.wait_serial(r"PRISMCHECK mc: [^\n]*Backend library: LWJGL version (\S+)|PRISMCHECK exit[^\n]*"
                             r"|title=Console window for[^\n]*",
                             int(os.environ.get("PRISM_DOWNLOAD_S", "3000")))
        if not self.check(bool(b) and b.group(1) is not None, "Prism downloads %s and the game starts" % version,
                          "%s after %d s" % (b.group(0).strip() if b else "nothing", time.time() - t0)):
            self.shot("no-game")
            print(self.serial()[-4000:])
            return
        self.check(b.group(1).startswith(lwjgl), "with LWJGL " + lwjgl, b.group(1))
        if os.environ.get("PRISM_FABRIC"):
            log = self.serial()
            m = re.search(r"Loading (\d+) mods", log)
            api = re.search(r"- fabric-api (\S+)", log)
            self.check(bool(m) and re.search(r"- fabricloader \S+", log) is not None,
                       "Fabric Loader loads the mods", m.group(0) if m else "no 'Loading N mods' line")
            self.check(bool(api), "Fabric API from Modrinth is among them", api.group(1) if api else "")
        s = self.wait_serial(r"PRISMCHECK mc: [^\n]*Sound engine started|PRISMCHECK exit[^\n]*", 900)
        al = re.search(r"OpenAL initialized on device ([^\n]*)", self.serial())
        self.check(bool(s) and "Sound engine" in s.group(0), "the sound engine starts (OpenAL)",
                   al.group(1).strip() if al else (s.group(0).strip() if s else "no line"))
        a = self.wait_serial(r"PRISMCHECK mc: [^\n]*Created: (\d+x\d+x\d+) minecraft:textures/atlas/blocks"
                             r"|PRISMCHECK exit[^\n]*", 900)
        self.check(bool(a) and a.group(1) is not None, "the resources load (block atlas)",
                   a.group(0).strip() if a else "no line")
        # softpipe draws a frame in seconds: give the title screen time. It is
        # dark and covers the middle of the screen; Prism's light window
        # behind it and the desktop are not.
        time.sleep(int(os.environ.get("PRISM_GAME_SETTLE", "60")))
        shot = self.shot("title")
        w, h, px = shot.width, shot.height, shot.pixels
        box = [px[(y * w + x) * 3:(y * w + x) * 3 + 3]
               for y in range(h * 3 // 10, h * 7 // 10, 3) for x in range(w // 4, w * 3 // 4, 3)]
        dark = sum(1 for p in box if p[0] * 3 + p[1] * 6 + p[2] < 1100) / len(box)
        colours = len(set(box))
        self.check(dark > 0.5 and colours > 60, "the title screen is drawn",
                   "%d%% dark, %d colours in the middle" % (dark * 100, colours))
        log = self.serial()
        self.check("PRISMCHECK exit" not in log, "Prism and the game are still running", "")
        crashes = log.count("User process crash")
        self.check(crashes == 0, "no process crashed", "%d" % crashes)

    @staticmethod
    def welcome_shown(shot):
        """Prism's empty-list overlay ("Welcome! Click Add Instance"): a block of
        pure black some 480 x 85 pixels; nothing else on screen is that black."""
        px = shot.pixels
        black = sum(1 for i in range(0, len(px), 3 * 7) if px[i] == 0 and px[i + 1] == 0 and px[i + 2] == 0)
        return black * 7 > 20000

    def body(self):
        if not self.check(bool(self.wait_serial(r"PRISMCHECK start", 600)), "the disk's autorun starts", ""):
            print(self.serial()[-3000:])
            return
        if os.environ.get("PRISM_FROM_STORE"):
            # store install prismlauncher: Prism, Qt, Java 21 and 25, LWJGL, JNA.
            st = self.wait_serial(r"PRISMCHECK store exit (\d+)[^\n]*", 3000)
            if not self.check(bool(st) and st.group(1) == "0", "the Store installs prismlauncher and what it needs",
                              st.group(0).strip() if st else "no end"):
                print("\n".join(l for l in self.serial().splitlines() if "PRISMCHECK store" in l)[-3000:])
                return
        v = self.wait_serial(r"PRISMCHECK log: [^\n]*Prism Launcher[^\n]*|PRISMCHECK exit[^\n]*", 180)
        if not self.check(bool(v) and "exit" not in v.group(0), "Prism starts",
                          v.group(0).strip() if v else "no line"):
            print(self.serial()[-4000:])
            return
        if os.environ.get("PRISM_LAUNCH"):
            self.launch_game(os.environ["PRISM_LAUNCH"])
            return
        if os.environ.get("PRISM_AGAIN"):
            # A second start on the same disk: no wizard, the instance listed.
            # Without a Microsoft account Prism shows its wizard at every start,
            # then with the account page alone (its "login" condition): the
            # language and Java must not be asked again.
            time.sleep(int(os.environ.get("PRISM_SETTLE", "40")))
            self.shot("again")
            self.check("Selected invalid language" not in self.serial(), "the language was kept")
            self.qmp.cmd("send-key", keys=[{"type": "qcode", "data": "alt"}, {"type": "qcode", "data": "f"}])
            time.sleep(15)
            # (The compositor's window lines interleave with Prism's on the
            # serial port, so windows are counted by the motion log.)
            opened = len(re.findall(r"\[motion\] window id=\d+ opened in", self.serial()))
            self.check(opened >= 2, "its main window opens after the wizard", "%d windows opened" % opened)
            if os.environ.get("PRISM_AGAIN_NEW"):
                # Make an instance from the main window (the disk has none).
                self.qmp.cmd("send-key", keys=[{"type": "qcode", "data": "ctrl"}, {"type": "qcode", "data": "n"}])
                time.sleep(30)
                self.qmp.cmd("send-key", keys=[{"type": "qcode", "data": "ret"}])
                made = self.wait_serial(r"PRISMCHECK instance [^\n]*", 1500)
                self.check(bool(made), "it makes an instance", made.group(0).strip() if made else "no instance")
                time.sleep(8)
                self.check(not self.welcome_shown(self.shot("made-again")), "the new instance is listed")
                return
            self.check(not self.welcome_shown(self.shot("main-again")), "the instance is listed after a restart")
            self.check(self.serial().count("User process crash") == 0, "no process crashed")
            return
        before = self.shot("desktop")
        time.sleep(int(os.environ.get("PRISM_SETTLE", "40")))
        shot = self.shot("prism")
        # Its window: a large area that differs from the desktop.
        w, h = shot.width, shot.height
        changed = sum(1 for y in range(60, h - 80, 6) for x in range(0, w, 6)
                      if shot.pixels[(y * w + x) * 3:(y * w + x) * 3 + 3]
                      != before.pixels[(y * w + x) * 3:(y * w + x) * 3 + 3])
        total = len(range(60, h - 80, 6)) * len(range(0, w, 6))
        self.check(changed > total // 8, "its window is drawn", "%d%% of the screen changed" % (changed * 100 // total))
        # The first-run wizard: Enter is Next on its first pages (language, Java,
        # look); its last asks for a Microsoft account (Enter would start the
        # sign-in), so Alt+F there is Finish.
        # The language page saves the row picked in its list, and nothing is
        # picked on a first start: click American English, its first row
        # (window at 48,9; the row at 24 px from its left, 146 from its top).
        win = re.findall(r"window id=\d+ x=(-?\d+) y=(-?\d+)[^\n]*title=Prism Launcher Quick Setup", self.serial())
        wx, wy = (int(win[-1][0]), int(win[-1][1])) if win else (48, 9)
        self.point(wx + 80, wy + 146)
        self.qmp.button(True)
        time.sleep(0.15)
        self.qmp.button(False)
        time.sleep(2)
        for page in range(3):
            self.qmp.cmd("send-key", keys=[{"type": "qcode", "data": "ret"}])
            time.sleep(6)
            self.shot("wizard-%d" % (page + 1))
        log = self.serial()
        java = re.search(r"java\.version=([0-9.]+)", log)
        self.check(bool(java) and "Java checker succeeded" in log, "the wizard finds Java",
                   java.group(1) if java else "no java checker result")
        xmx = re.search(r"-Xmx(\d+)m", log)
        self.check(bool(xmx) and int(xmx.group(1)) >= 1024, "it knows the RAM",
                   "-Xmx%sm" % (xmx.group(1) if xmx else "?"))
        self.qmp.cmd("send-key", keys=[{"type": "qcode", "data": "alt"}, {"type": "qcode", "data": "f"}])
        time.sleep(15)
        self.shot("main")
        # A new instance (Ctrl+N): the dialog lists Minecraft's versions from
        # Prism's metadata server; Enter makes one of the newest release.
        self.qmp.cmd("send-key", keys=[{"type": "qcode", "data": "ctrl"}, {"type": "qcode", "data": "n"}])
        time.sleep(30)
        self.shot("new-instance")
        self.qmp.cmd("send-key", keys=[{"type": "qcode", "data": "ret"}])
        time.sleep(20)
        self.shot("downloading")
        # Making it downloads the game: client, libraries, every asset.
        made = self.wait_serial(r"PRISMCHECK instance [^\n]*", int(os.environ.get("PRISM_DOWNLOAD_S", "1500")))
        self.check(bool(made), "it makes an instance and downloads the game",
                   made.group(0).strip() if made else "no instance")
        time.sleep(5)
        listed = not self.welcome_shown(self.shot("instance"))
        self.check(listed, "the new instance is listed")
        if not listed:
            # Repaint everything (maximize: a resize) to tell a stale screen
            # from a list that never heard of the instance.
            win = re.findall(r"window id=\d+ x=(-?\d+) y=(-?\d+) w=(\d+) h=", self.serial())
            x, y, w = max(((int(a), int(b), int(c)) for a, b, c in win), key=lambda t: t[2]) if win else (76, 19, 800)  # the main window: the widest
            self.point(x + w - 72, y + 20)
            self.qmp.button(True)
            time.sleep(0.15)
            self.qmp.button(False)
            time.sleep(8)
            print("[prism-check] after a full repaint the instance is %s" %
                  ("listed" if not self.welcome_shown(self.shot("repainted")) else "still not listed"))
        log = self.serial()
        self.check("PRISMCHECK exit" not in log, "it is still running",
                   (re.search(r"PRISMCHECK exit[^\n]*", log).group(0) if "PRISMCHECK exit" in log else ""))
        crashes = log.count("User process crash")
        self.check(crashes == 0, "no process crashed", "%d" % crashes)


if __name__ == "__main__":
    sys.exit(PrismCheck(main_args()).run())
