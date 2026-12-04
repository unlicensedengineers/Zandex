#!/usr/bin/env python3
"""The desktop's sound tray (audio plan step 7), checked in QEMU over QMP.

Boots the system image (build/iboot.iso) with an HDA codec, then works the
taskbar like a user: the tray icon opens the sound popup, a press on its
slider and a drag set the master volume, the wheel over the icon steps it,
the mute button and the keyboard's mute/volume keys (QMP qcodes audiomute,
volumeup, volumedown) toggle and step it, and a press elsewhere closes the
popup. audio-manager logs every master change ("[audio.manager] master N%"),
which is what the checks read; screendumps land in OUT_DIR.

  python tray_check.py --qemu QEMU.exe --firmware DIR --iso ISO --out OUT_DIR [--whpx]

Run with Windows' Python and QEMU (WHPX) from Git Bash, or Linux's with KVM.
"""
import argparse
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "netsurf-suite"))
from drive import Image, Qmp  # noqa: E402


class Tray:
    def __init__(self, args):
        self.args = args
        self.serial_path = os.path.join(args.out, "tray.serial.log")
        self.passed = 0
        self.failed = 0
        self.pointer = None
        self.shots = 0

    def serial(self):
        try:
            with open(self.serial_path, "rb") as f:
                return f.read().decode("latin-1")
        except OSError:
            return ""

    def wait_serial(self, pattern, timeout):
        end = time.time() + timeout
        while time.time() < end:
            if re.search(pattern, self.serial()):
                return True
            time.sleep(0.2)
        return False

    def check(self, ok, name, detail=""):
        print("[tray] %s: %s%s" % ("PASS" if ok else "FAIL", name, (" (%s)" % detail) if detail else ""), flush=True)
        if ok:
            self.passed += 1
        else:
            self.failed += 1

    def masters(self):
        return [int(v) for v in re.findall(r"\[audio\.manager\] master (\d+)%", self.serial())]

    def mutes(self):
        return re.findall(r"\[audio\.manager\] master \d+%( muted)?\r?\n", self.serial())

    def last_master(self, before, timeout=3.0):
        """The newest master line after `before` lines, waiting for it."""
        end = time.time() + timeout
        while time.time() < end:
            m = re.findall(r"\[audio\.manager\] master (\d+)%( muted)?", self.serial())
            if len(m) > before:
                return int(m[-1][0]), bool(m[-1][1]), len(m)
            time.sleep(0.1)
        return None, None, before

    def count(self):
        return len(re.findall(r"\[audio\.manager\] master \d+%", self.serial()))

    def shot(self, name):
        self.shots += 1
        path = os.path.abspath(os.path.join(self.args.out, "tray-%02d-%s.ppm" % (self.shots, name)))
        return self.qmp.screendump(path)

    # The pointer: QEMU's usb-mouse is relative; home at (0, 0) first.
    def steps(self, dx, dy):
        while dx or dy:
            sx = max(-40, min(40, dx))
            sy = max(-40, min(40, dy))
            self.qmp.move(sx, sy)
            dx -= sx
            dy -= sy
            time.sleep(0.06)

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
        time.sleep(0.15)

    def click(self, x, y):
        self.point(x, y)
        self.press(True)
        self.press(False)
        time.sleep(0.4)

    def wheel(self, up):
        b = "wheel-up" if up else "wheel-down"
        self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": True, "button": b}}])
        self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": False, "button": b}}])
        time.sleep(0.4)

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
               "-device", "ich9-intel-hda,msi=on", "-device", "hda-output,audiodev=snd0",
               "-audiodev", "none,id=snd0",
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
            self.check(self.wait_serial(r"\[audio\.manager\] ready: output", 30), "audio-manager is up")
            time.sleep(3)
            self.steps_all()
        finally:
            try:
                self.qmp.cmd("quit")
            except Exception:
                pass
            try:
                qemu.wait(10)
            except Exception:
                qemu.kill()
        print("[tray] SCORE pass=%d fail=%d" % (self.passed, self.failed), flush=True)
        return 0 if self.failed == 0 else 1

    def steps_all(self):
        img = self.shot("desktop")
        w, h = img.width, img.height
        # scene.cpp: the bar is 12 px from the edges, 52 high; the sound
        # button 36x36 at bar.right() - 120; the popup (sound.cpp) 300 wide,
        # 193 high with the picker closed, at the bar's right, 8 px above it:
        # "Sound", the picker at 40 (36 high), the mute button and the
        # 176 px track at 84, the network row.
        bar_right, bar_y = w - 12, h - 12 - 52
        icon = (bar_right - 120 + 18, bar_y + 26)
        card_h = 193
        card = (bar_right - 300, bar_y - 8 - card_h)
        picker = (card[0] + 150, card[1] + 40 + 18)
        mute = (card[0] + 12 + 16, card[1] + 84 + 16)
        track_x = card[0] + 56
        track_w = 176
        track_y = card[1] + 84 + 16

        # Aster's text colour (text/primary, #202337) is exact somewhere in
        # the card once it is drawn; the wallpaper has none of it.
        def popup_text(image, top=None, bottom=None):
            return image.find((0x20, 0x23, 0x37), (card[0], card[1] if top is None else top, card[0] + 300,
                                                   card[1] + card_h if bottom is None else bottom))[0]

        before_text = popup_text(img)
        n = self.count()
        self.click(*icon)
        img = self.shot("popup")
        self.check(popup_text(img) > before_text + 50, "the tray icon opens the popup",
                   "%d -> %d text pixels" % (before_text, popup_text(img)))

        # The output picker grows upward into its list (Auto and the HDA
        # output); Escape closes the list, not the popup.
        self.click(*picker)
        img = self.shot("picker")
        above = popup_text(img, top=card[1] - 140, bottom=card[1])
        self.check(above > 50, "the picker opens its list above", "%d text pixels above the card" % above)
        self.qmp.keys("esc")
        time.sleep(0.6)
        img = self.shot("picker-closed")
        self.check(popup_text(img) > before_text + 50, "Escape closes the list, not the popup",
                   "%d text pixels" % popup_text(img))

        # A press a quarter along the slider, then a drag to three quarters.
        self.point(track_x + track_w // 4, track_y)
        self.press(True)
        v, _, n = self.last_master(n)
        self.check(v is not None and abs(v - 25) <= 2, "a press on the slider sets 25%", "got %s" % v)
        self.steps(track_w // 2, 0)
        self.pointer = (track_x + 3 * track_w // 4, track_y)
        time.sleep(0.5)
        self.press(False)
        v, _, n = self.last_master(n)
        self.check(v is not None and abs(v - 75) <= 3, "a drag moves it to 75%", "got %s" % v)
        self.shot("slider75")

        # The wheel over the icon: two notches down, one up (5 % each).
        self.point(*icon)
        start = v if v is not None else 75
        self.wheel(False)
        self.wheel(False)
        self.wheel(True)
        time.sleep(0.5)
        v, _, n = self.last_master(n - 0)
        ms = self.masters()
        self.check(ms[-1] == start - 5, "the wheel steps it", "last %s, want %d" % (ms[-1:], start - 5))
        n = self.count()

        # The mute button.
        self.click(*mute)
        v, muted, n = self.last_master(n)
        self.check(muted is True, "the mute button mutes", "got %s %s" % (v, muted))
        self.shot("muted")
        self.click(*mute)
        v, muted, n = self.last_master(n)
        self.check(muted is False, "and unmutes", "got %s %s" % (v, muted))

        # A press elsewhere closes it.
        self.click(w // 2, h // 3)
        img = self.shot("closed")
        self.check(popup_text(img) <= before_text + 50, "a press elsewhere closes the popup",
                   "%d text pixels" % popup_text(img))

        # The keyboard's keys, whatever has the focus.
        ms = self.masters()
        cur = ms[-1] if ms else 0
        self.qmp.keys("volumeup")
        v, _, n = self.last_master(n)
        self.check(v == min(100, cur + 5), "volume up", "got %s, want %d" % (v, min(100, cur + 5)))
        self.qmp.keys("volumedown")
        self.qmp.keys("volumedown")
        time.sleep(0.6)
        ms = self.masters()
        self.check(ms[-1] == max(0, cur - 5), "volume down", "got %s, want %d" % (ms[-1], max(0, cur - 5)))
        n = self.count()
        self.qmp.keys("audiomute")
        v, muted, n = self.last_master(n)
        self.check(muted is True, "the mute key", "got %s %s" % (v, muted))
        self.shot("keys")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--firmware", required=True, help="the directory with the OVMF code and vars files")
    ap.add_argument("--code-name", default="edk2-x86_64-code.fd")
    ap.add_argument("--vars-name", default="edk2-i386-vars.fd")
    ap.add_argument("--iso", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--qmp-port", type=int, default=18421)
    ap.add_argument("--whpx", action="store_true")
    return Tray(ap.parse_args()).run()


if __name__ == "__main__":
    sys.exit(main())
