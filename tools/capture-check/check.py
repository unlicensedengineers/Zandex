#!/usr/bin/env python3
"""Screen capture (<instantos/capture.h>, the compositor's capture sessions),
checked in QEMU.

Boots the system image (build/iboot.iso) on an empty ext4 root disk, opens the
terminal and, over QMP like a user, runs /bin/capture-test:
  - the first session asks "Allow capture-test to see your screen?" (the card
    is drawn); Escape says no, and the answer is kept (a second try is refused
    without asking);
  - with the answer deleted (`setting delete`), Enter allows it: a frame of
    the screen comes back, the same as QEMU's screendump of it;
  - nothing changing copies (almost) nothing;
  - a window's session gives the terminal's content at its size;
  - while a session runs the taskbar shows the sharing button; its popup's
    Stop ends the session (capture-test sees it end);
  - with the cube turning, a session at 30 frames a second gets about that
    many, and copying them costs the compositor little.
The frames are read off the disk with debugfs (WSL's on Windows).

  python check.py --qemu QEMU.exe --firmware DIR --iso ISO --disk EXT4.img --out OUT_DIR [--whpx]
"""
import argparse
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "netsurf-suite"))
from drive import Image, Qmp  # noqa: E402

QCODES = {" ": ("spc",), "|": ("shift", "backslash"), ">": ("shift", "dot"), "/": ("slash",), ".": ("dot",),
          "-": ("minus",), "_": ("shift", "minus"), "&": ("shift", "7"), "2": ("2",)}

TASKBAR_H, TASKBAR_MARGIN, TRAY = 52, 12, 36
ACCENT = (0x25, 0x59, 0xe0)   # accent/primary, Zandex light (action)
DANGER_SOFT = (0xfd, 0xee, 0xe6)   # status/danger-bg (Zandex light): the sharing button
DANGER = (0xb4, 0x48, 0x1a)        # status/danger (Zandex light)


def pixel(img, x, y):
    i = (y * img.width + x) * 3
    return tuple(img.pixels[i:i + 3])


def differing(a, b, box, ax=0, ay=0, tolerance=24):
    """The share of pixels in `box` of b that differ from a at (x - ax, y - ay)."""
    x0, y0, x1, y1 = box
    bad = total = 0
    for y in range(y0, y1, 2):
        for x in range(x0, x1, 2):
            total += 1
            if max(abs(p - q) for p, q in zip(pixel(a, x - ax, y - ay), pixel(b, x, y))) > tolerance:
                bad += 1
    return bad / max(1, total)


class Check:
    def __init__(self, args):
        self.args = args
        self.serial_path = os.path.join(args.out, "capture.serial.log")
        self.passed = self.failed = 0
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
            found = re.findall(pattern, self.serial())
            if len(found) >= count:
                return found[count - 1]
            time.sleep(0.2)
        return None

    def check(self, ok, name, detail=""):
        print("[capture] %s: %s%s" % ("PASS" if ok else "FAIL", name, (" (%s)" % detail) if detail else ""),
              flush=True)
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        return ok

    def shot(self, name):
        self.shots += 1
        return self.qmp.screendump(os.path.abspath(os.path.join(self.args.out, "cap-%02d-%s.ppm" % (self.shots, name))))

    def steps(self, dx, dy):
        while dx or dy:
            sx = max(-40, min(40, dx))
            sy = max(-40, min(40, dy))
            self.qmp.move(sx, sy)
            dx -= sx
            dy -= sy
            time.sleep(0.05)

    def point(self, x, y):
        if getattr(self, "pointer", None) is None:
            self.steps(-4000, -4000)
            time.sleep(0.3)
            self.pointer = (0, 0)
        self.steps(x - self.pointer[0], y - self.pointer[1])
        self.pointer = (x, y)
        time.sleep(0.3)

    def click(self):
        for down in (True, False):
            self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": down, "button": "left"}}])
            time.sleep(0.08)

    def type_text(self, text):
        for ch in text:
            if ch.isalnum():
                keys = (ch.lower(),) if not ch.isupper() else ("shift", ch.lower())
            else:
                keys = QCODES[ch]
            self.qmp.keys(*keys)
            time.sleep(0.06)

    def run_line(self, text, wait=1.5):
        self.type_text(text)
        self.qmp.keys("ret")
        time.sleep(wait)

    def wsl_path(self, path):
        m = re.match(r"([A-Za-z]):[\\/](.*)", path)
        return "/mnt/%s/%s" % (m.group(1).lower(), m.group(2).replace("\\", "/")) if os.name == "nt" and m else path

    def debugfs(self, command):
        base = ["wsl.exe", "-e", "/sbin/debugfs"] if os.name == "nt" else ["debugfs"]
        return subprocess.run(base + ["-R", command, self.wsl_path(os.path.abspath(self.args.disk))],
                              capture_output=True, text=True).stdout

    def read_bytes(self, path):
        out = self.read_file(path)
        if not out:
            return None
        with open(out, "rb") as f:
            return f.read()

    def read_file(self, path):
        out = os.path.abspath(os.path.join(self.args.out, "disk-" + os.path.basename(path)))
        if os.path.exists(out):
            os.remove(out)
        self.debugfs('dump "%s" "%s"' % (path, self.wsl_path(out)))
        return out if os.path.exists(out) and os.path.getsize(out) > 0 else None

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
               "-m", "2G", "-smp", str(a.smp), "-display", "none", "-monitor", "none",
               "-qmp", "%s,server=on,wait=off" % qmp_addr,
               "-fw_cfg", "name=opt/instantos/autologin,string=root",
               "-serial", "file:%s" % self.serial_path, "-no-reboot"]
        cmd += ["-accel", "whpx,kernel-irqchip=off"] if a.whpx else ["-accel", "kvm", "-cpu", "max,+tsc"]
        qemu = subprocess.Popen(cmd)
        try:
            self.qmp = Qmp(qmp_addr)
            self.check(self.wait_serial(r"\[graphics\.compositor\] ready", 180) is not None, "the desktop is up")
            time.sleep(3)
            self.drive()
            time.sleep(4)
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
        print("[capture] SCORE pass=%d fail=%d" % (self.passed, self.failed), flush=True)
        return 0 if self.failed == 0 else 1

    def tray_button(self, w, h):
        bar_y = h - TASKBAR_MARGIN - TASKBAR_H
        bar_right = w - TASKBAR_MARGIN
        sound_x = bar_right - 120
        network_x = sound_x - 4 - TRAY
        x = network_x - 4 - TRAY
        return (x, bar_y + (TASKBAR_H - TRAY) // 2, x + TRAY, bar_y + (TASKBAR_H - TRAY) // 2 + TRAY)

    def drive(self):
        self.qmp.keys("meta_l", "t")
        self.check(self.wait_serial(r"title=Terminal", 30) is not None, "the terminal opens")
        time.sleep(4)
        self.run_line("mkdir -p /root")   # an empty disk has no home yet
        self.run_line("capture-test list > /root/list.txt")
        self.check(self.wait_serial(r"\[capture-test\] window \d+ \d+x\d+ app=\S+ title=Terminal", 15) is not None,
                   "the terminal is among the windows that can be shared")

        # The question; Escape says no, and the answer is kept.
        before = self.shot("before")
        w, h = before.width, before.height
        self.run_line("capture-test grab -o /root/denied.ppm", 1)
        asked = self.wait_serial(r"\[capture\] asking: allow (\S+) to see your screen\?", 20)
        self.check(asked == "capture-test", "the first session asks the user", str(asked))
        time.sleep(1.5)
        card = self.shot("question")
        # The card (440 x 200, centred) is white over a white window; its Allow
        # button is the accent (Zandex blue).
        box = (w // 2 - 220, h // 2 - 100, w // 2 + 220, h // 2 + 100)
        allow, _ = card.find(ACCENT, box)
        self.check(allow > 400, "the question is drawn in the middle of the screen, Allow in the accent",
                   "%d accent pixels" % allow)
        self.qmp.keys("esc")
        self.check(self.wait_serial(r"\[capture-test\] open screen: denied", 10) is not None, "Escape says no")
        time.sleep(1)
        self.run_line("capture-test grab -o /root/denied.ppm", 3)
        twice = self.wait_serial(r"\[capture-test\] open screen: denied", 10, 2)
        asked_again = len(re.findall(r"\[capture\] asking:", self.serial()))
        self.check(twice is not None and asked_again == 1, "the answer is kept: refused again without asking",
                   "asked %d times" % asked_again)

        # Allowed: a frame of the screen as it is.
        self.run_line("setting delete capture.allow.capture-test", 1)
        self.run_line("capture-test grab -n 2 -o /root/screen.ppm", 1)
        self.check(self.wait_serial(r"\[capture\] asking: allow capture-test", 20, 2) is not None, "asked again")
        time.sleep(1)
        self.qmp.keys("ret")
        self.check(self.wait_serial(r"\[capture-test\] wrote /root/screen\.ppm", 20) is not None, "Enter allows it")
        self.screen_shot = self.shot("screen")
        time.sleep(1)

        # Idle: the pointer still, nothing animating.
        self.run_line("capture-test idle 4 > /root/idle.txt", 6)   # nothing printed in the terminal meanwhile
        idle = self.wait_serial(r"\[capture-test\] idle: (\d+) frames and (\d+) bytes copied", 15)
        if self.check(idle is not None, "an idle session finishes"):
            # The terminal's caret blinks and the clock may tick: a frame then
            # copies what changed, never the screen.
            frames, copied = int(idle[0]), int(idle[1])
            # The first frame of a session is the whole screen; the rest only what changed.
            whole = max(1, frames - 1) * w * h * 4
            copied = max(0, copied - w * h * 4)
            self.check(frames <= 12 and copied < whole // 20, "little changing copies little",
                       "%d frames, %d bytes in 4 s, %.1f%% of whole frames" % (frames, copied, 100.0 * copied / whole))

        # A window: the terminal's content.
        m = re.search(r"\[capture-test\] window (\d+) (\d+)x(\d+) app=\S+ title=Terminal", self.serial())
        if m:
            self.window_size = (int(m.group(2)), int(m.group(3)))
            self.run_line("capture-test grab -w %s -o /root/window.ppm" % m.group(1), 4)
            self.check(self.wait_serial(r"\[capture-test\] wrote /root/window\.ppm", 15) is not None,
                       "a window's session gives a frame")
            self.window_shot = self.shot("window")
            g = re.findall(r"window id=\d+ x=(-?\d+) y=(-?\d+) w=\d+ h=\d+ title=Terminal", self.serial())
            self.window_pos = (int(g[-1][0]), int(g[-1][1])) if g else None

        # The sharing button and Stop.
        self.run_line("capture-test hold > /root/hold.txt &", 3)
        self.check(self.wait_serial(r"\[capture\] opened session \d+ \(capture-test", 15, 4) is not None,
                   "a held session is open")
        time.sleep(1.5)
        held = self.shot("sharing")
        bar = (w // 2, h - TASKBAR_MARGIN - TASKBAR_H, w - TASKBAR_MARGIN, h - TASKBAR_MARGIN)
        count, found = held.find(DANGER_SOFT, bar)
        self.check(count > 400 and found[0] > self.tray_button(w, h)[0] - 60,
                   "the taskbar shows the sharing button left of the tray", "%d pixels at %s" % (count, found))
        bx = found if count else self.tray_button(w, h)
        self.point((bx[0] + bx[2]) // 2, (bx[1] + bx[3]) // 2)
        self.click()
        self.check(self.wait_serial(r"\[capture\] popup opened", 10) is not None, "a click opens its popup")
        time.sleep(1)
        self.shot("popup")
        # The popup: 320 wide, right edge at the button's, Stop at its right.
        popup_h = 52 + 52 + 12
        card_x = bx[2] - 320
        card_y = (h - TASKBAR_MARGIN - TASKBAR_H) - 8 - popup_h
        self.point(card_x + 320 - 16 - 36, card_y + 52 + 26)
        self.click()
        self.check(self.wait_serial(r"\[capture\] stopped from the taskbar: capture-test", 10) is not None,
                   "Stop ends the session")
        self.check(self.wait_serial(r"\[capture-test\] hold: ended \(state 1\)", 10) is not None,
                   "and the program sees it end")
        time.sleep(1.5)
        gone = self.shot("stopped")
        left, _ = gone.find(DANGER_SOFT, bar)
        self.check(left == 0, "the sharing button goes", "%d of its pixels left" % left)

        # Frames a second with something moving: the cube.
        self.qmp.keys("meta_l", "c")
        self.check(self.wait_serial(r"title=Cube", 30) is not None, "the cube opens")
        time.sleep(3)
        self.qmp.keys("meta_l", "t")   # back to the terminal (it is running)
        time.sleep(2)
        self.run_line("capture-test watch 6 -f 30", 9)
        watch = self.wait_serial(r"\[capture-test\] watch: (\d+) frames in ([\d.]+) s \(([\d.]+) a second\), (\d+) "
                                 r"skipped, \d+ made, \d+ KiB copied, mean damage (\d+) px, ([\d.]+) ms", 25)
        if self.check(watch is not None, "a watching session finishes"):
            fps, copy_ms = float(watch[2]), float(watch[5])
            self.check(fps >= self.args.min_fps, "frames come while the cube turns", "%.1f a second" % fps)
            self.check(copy_ms < 4.0, "each frame costs the compositor little", "%.2f ms a frame" % copy_ms)

        # Recording: Win+Alt+R with the cube turning, Stop on the bar.
        self.qmp.keys("meta_l", "alt", "r")
        started = self.wait_serial(r"\[capture\] recording started", 30)
        self.check(started is not None and "asking: allow screenrec" not in self.serial(),
                   "Win+Alt+R starts recording without a question")
        rec = self.wait_serial(r"@recording (\S+) (\d+)x(\d+) (\d+) (\S+)", 20)
        self.check(rec is not None, "the recorder writes a file", str(rec))
        time.sleep(2)
        bar_shot = self.shot("recording")
        bar = (w // 2 - 140, 12, w // 2 + 140, 56)
        red, _ = bar_shot.find(DANGER, bar)
        self.check(red > 20, "the bar at the top shows the red dot and Stop", "%d danger pixels" % red)
        time.sleep(4)
        # Stop: the bar's right end (280 wide, centred, 44 high at 12; Stop 64 wide, 10 from the end).
        self.point(w // 2 + 140 - 10 - 32, 12 + 22)
        self.click()
        self.check(self.wait_serial(r"\[capture\] recording stopped", 10) is not None, "Stop on the bar stops it")
        saved = self.wait_serial(r"@saved (\S+) ([\d.]+) (\d+) (\d+)", 30)
        if self.check(saved is not None, "the file is saved", str(saved)):
            self.recording = saved[0]
            seconds, frames = float(saved[1]), int(saved[3])
            self.check(5.0 <= seconds <= 12.0 and frames >= seconds * 10, "about the time recorded, frames as it moved",
                       "%.1f s, %d frames, %s bytes" % (seconds, frames, saved[2]))
            time.sleep(1)
            self.run_line("ffmpeg -hide_banner -i %s -f framemd5 /root/rec.md5 2> /root/rec.err" % saved[0], 15)
        self.run_line("sync", 2)

    def files(self):
        if getattr(self, "recording", None):
            err = (self.read_bytes("/root/rec.err") or b"").decode("latin-1")
            md5 = (self.read_bytes("/root/rec.md5") or b"").decode("latin-1")
            video = sum(1 for l in md5.splitlines() if l.startswith("0,"))
            audio = sum(1 for l in md5.splitlines() if l.startswith("1,"))
            self.check("Video: h264" in err and "Audio: aac" in err, "the MP4 holds H.264 and AAC",
                       " | ".join(l.strip() for l in err.splitlines() if "Stream #" in l)[:200])
            self.check(video >= 50 and audio >= 100, "FFmpeg decodes every frame of it",
                       "%d video frames, %d audio frames" % (video, audio))
        path = self.read_file("/root/screen.ppm")
        if self.check(path is not None, "the screen's frame is on the disk"):
            frame = Image(path)
            shot = getattr(self, "screen_shot", None)
            if shot:
                self.check(frame.width == shot.width and frame.height == shot.height, "it is the screen's size",
                           "%dx%d vs %dx%d" % (frame.width, frame.height, shot.width, shot.height))
                # The terminal's last lines and the clock may have moved since.
                box = (0, 0, shot.width, shot.height - TASKBAR_H - TASKBAR_MARGIN - 1)
                frac = differing(frame, shot, box)
                self.check(frac < 0.05, "it is the screen as QEMU shows it", "%.1f%% differs" % (100 * frac))
        path = self.read_file("/root/window.ppm")
        if self.check(path is not None, "the window's frame is on the disk"):
            frame = Image(path)
            size = getattr(self, "window_size", None)
            self.check(size is not None and (frame.width, frame.height) == size, "it is the window's content's size",
                       "%dx%d vs %s" % (frame.width, frame.height, size))
            shot, pos = getattr(self, "window_shot", None), getattr(self, "window_pos", None)
            if shot and pos:
                cx, cy = pos[0] + 1, pos[1] + 40
                box = (cx, cy, cx + frame.width, cy + min(frame.height, 200))
                frac = differing(frame, shot, box, cx, cy)
                self.check(frac < 0.05, "it is the terminal's content", "%.1f%% differs" % (100 * frac))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--firmware", required=True)
    ap.add_argument("--code-name", default="edk2-x86_64-code.fd")
    ap.add_argument("--vars-name", default="edk2-i386-vars.fd")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--disk", required=True, help="an empty ext4 image")
    ap.add_argument("--out", required=True)
    ap.add_argument("--qmp-port", type=int, default=18461)
    ap.add_argument("--smp", type=int, default=2)
    ap.add_argument("--min-fps", type=float, default=15.0)
    ap.add_argument("--whpx", action="store_true")
    return Check(ap.parse_args()).run()


if __name__ == "__main__":
    sys.exit(main())
