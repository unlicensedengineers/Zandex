#!/usr/bin/env python3
"""YouTube with sound in chrome (run-youtube.sh, hippo KVM; loads the real
site). First pages/youtube.html (served by the host as http://10.0.2.2:PORT)
plays a video through the IFrame API, which logs its state and position every
second: it must play, its position keep pace with the clock, the window's
video area change, and QEMU's recording of the HDA codec hold sound. Then the
watch page itself (typed in the address bar): its picture must move and its
sound be recorded. [crtube] SCORE ... fail=0."""
import os
import re
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "netsurf-suite"))
import drive  # noqa: E402
TITLE_BAR = 40

OUT = os.environ["OUT_DIR"]
# run-youtube-win.sh: Windows' QEMU (QMP on TCP), chrome started by an
# /autorun.sh that says START_MARKER; QEMU is told to quit at the end.
START_MARKER = os.environ.get("START_MARKER", "[crtest] shell started")


class Args:
    out = OUT
    serial = os.path.join(OUT, "serial.log")
    qmp = os.environ.get("QMP", os.path.join(OUT, "qmp.sock"))

CAPTURE = os.path.join(OUT, "capture.wav")
VIDEO = os.environ.get("YT_VIDEO", "aqz-KE-bpKQ")
START = os.environ.get("YT_START", "60")


def capture_frames():
    """The recording's frames so far (QEMU writes the header's sizes at exit)."""
    try:
        raw = open(CAPTURE, "rb").read()[44:]
    except OSError:
        return 0
    return len(raw) // 4


def loud_fraction(start_frame, end_frame, rate=48000):
    """The share of 100 ms windows between the two frames with sound in them."""
    with open(CAPTURE, "rb") as f:
        f.seek(44 + start_frame * 4)
        raw = f.read((end_frame - start_frame) * 4)
    raw = raw[:len(raw) - len(raw) % 4]
    data = struct.unpack("<%dh" % (len(raw) // 2), raw)
    left = data[0::2]
    step = rate // 10
    windows = [left[i:i + step] for i in range(0, len(left) - step + 1, step)]
    if not windows:
        return 0.0, 0
    loud = sum(1 for w in windows if (sum(v * v for v in w) / len(w)) ** 0.5 > 300)
    peak = max(abs(v) for v in left) if left else 0
    return loud / len(windows), peak


def differs(a, b, box):
    """Pixels (sampled every 4th) that changed noticeably inside `box`."""
    x0, y0, x1, y1 = box
    n = 0
    for yy in range(max(0, y0), min(a.height, y1), 4):
        for xx in range(max(0, x0), min(a.width, x1), 4):
            i = (yy * a.width + xx) * 3
            if abs(a.pixels[i] - b.pixels[i]) + abs(a.pixels[i + 1] - b.pixels[i + 1]) + \
                    abs(a.pixels[i + 2] - b.pixels[i + 2]) > 40:
                n += 1
    return n


class Check(drive.Drive):
    QCODES = dict(drive.Drive.QCODES, **{"?": ("shift", "slash"), "=": ("equal",), "_": ("shift", "minus"),
                                         "&": ("shift", "7")})

    def __init__(self):
        super().__init__(Args)

    def check(self, ok, what, detail=""):
        detail = ("%s, " % detail if detail else "") + "t=%.0fs" % (time.time() - self.start)
        self.total += 1
        self.passed += bool(ok)
        print("[crtube] %s %s (%s)" % ("PASS" if ok else "FAIL", what, detail), flush=True)
        return ok

    def shot(self, tag):
        self.shot_no += 1
        return self.qmp.screendump(os.path.join(OUT, "yt-%d-%s.ppm" % (self.shot_no, tag)))

    def window(self):
        m = re.search(r"\[graphics\.compositor\] window id=\d+ x=(-?\d+) y=(-?\d+) w=(\d+) h=(\d+) title=",
                      self.serial())
        return tuple(int(v) for v in m.groups()) if m else None

    def ticks(self, since=0):
        return [(int(s), float(t), q) for s, t, q in re.findall(
            r"yt: tick state=(-?\d+) t=([\d.]+) quality=(\S+)", self.serial()[since:])]

    def picture_moves(self, box, tag):
        a = self.shot(tag + "-a")
        time.sleep(3)
        b = self.shot(tag + "-b")
        return differs(a, b, box)

    def sound(self, seconds, what):
        start = capture_frames()
        time.sleep(seconds)
        end = capture_frames()
        if end - start < 48000 * seconds // 2:
            self.check(False, what, "only %.1f s recorded in %d s" % ((end - start) / 48000, seconds))
            return
        share, peak = loud_fraction(start, end)
        self.check(share >= 0.6, what, "sound in %.0f%% of %.1f s recorded, peak %d" %
                   (share * 100, (end - start) / 48000, peak))

    def run(self):
        if not self.wait(lambda: START_MARKER in self.serial(), int(os.environ.get("START_TIMEOUT", "240")), 2):
            self.check(False, "chrome started")
            return
        self.qmp = drive.Qmp(Args.qmp)
        win = self.wait(self.window, 180, 2)
        self.check(win is not None, "its window is on the desktop", str(win))
        if not win:
            return
        x, y, w, h = win
        content = (x, y + TITLE_BAR, x + w, y + h)

        # The embedded player.
        ready = self.wait(lambda: re.search(r"yt: (ready|error.*)", self.serial()), 180, 2)
        self.check(ready is not None and ready.group(1) == "ready", "the IFrame API's player is ready",
                   ready.group(0) if ready else "nothing from the page")
        playing = self.wait(lambda: [t for t in self.ticks() if t[0] == 1] or
                            ("yt: error" in self.serial() and [None]), 180, 2)
        if playing == [None]:
            err = re.search(r"yt: error[^\"]*", self.serial())
            self.check(False, "the video plays", err.group(0) if err else "error")
            return
        self.shot("embed")
        self.check(bool(playing), "the video plays", "first playing tick %s" % (playing[0],) if playing else
                   "ticks %s" % (self.ticks()[-3:],))
        if not playing:
            return
        mark = len(self.serial())
        t0 = time.time()
        self.sound(20, "the embedded video's sound is recorded")
        wall = time.time() - t0
        later = [t for t in self.ticks(mark) if t[0] == 1]
        advanced = later[-1][1] - later[0][1] if len(later) >= 2 else 0
        self.check(advanced >= 0.8 * (wall - 2), "its position keeps pace with the clock",
                   "%.1f s of video in %.1f s, quality %s" % (advanced, wall, later[-1][2] if later else "?"))
        moved = self.picture_moves(content, "embed")
        self.check(moved > 200, "its picture moves", "%d sampled pixels changed in 3 s" % moved)
        stalls = len(re.findall(r"yt: state 3", self.serial()[mark:]))
        self.check(stalls <= 2, "it hardly ever buffers", "%d buffering states while playing" % stalls)

        # The watch page.
        self.use_usb_mouse()
        self.click(x + 400, y + 103)
        self.qmp.keys("ctrl", "a")
        self.type_text("https://www.youtube.com/watch?v=" + VIDEO + "&t=" + START)
        time.sleep(10)   # the suggestions catch up slowly
        self.qmp.keys("ret")
        time.sleep(40)
        self.shot("watch")
        self.sound(20, "the watch page's sound is recorded")
        moved = self.picture_moves(content, "watch")
        self.check(moved > 200, "the watch page's picture moves", "%d sampled pixels changed in 3 s" % moved)

        serial = self.serial()
        crashes = re.findall(r"\[signal\] pid \d+ \([^)]*\) killed by signal (?!15)\d+|User process crash|"
                             r"exited unexpectedly", serial)
        self.check(not crashes and "[crtest] shell ended" not in serial, "nothing crashed", str(crashes[:3]))

    def score(self):
        print("[crtube] SCORE pass=%d total=%d fail=%d" % (self.passed, self.total, self.total - self.passed),
              flush=True)
        return self.total > 0 and self.passed == self.total


def main():
    c = Check()
    try:
        c.run()
    finally:
        ok = c.score()
        if os.environ.get("QUIT_AT_END") and getattr(c, "qmp", None):
            try:
                c.qmp.cmd("quit")
            except Exception:
                pass
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
