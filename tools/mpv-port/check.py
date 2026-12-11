#!/usr/bin/env python3
"""mpv in QEMU (tools/run-game-check.sh GAME=mpv): it plays a VP9 + Opus WebM
clip (build/mpv/clip.webm: FFmpeg's moving test pattern with a tone, made by
tools/mpv-port/make-clip.sh) on a loop. The window opens, the sound stream goes
to audio-manager, the picture is the clip and moves, Space pauses it (the
picture holds still) and resumes it, the right arrow seeks, q quits and mpv
exits with status 0.
"""
import os
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "games-port"))
from freedoom_check import GameCheck, colours, differ, main_args  # noqa: E402


class MpvCheck(GameCheck):
    name = "mpv-check"

    def body(self):
        if not self.opened():
            return
        self.check(bool(self.wait_serial(r"\[audio\] stream opened", 30)), "its sound goes to audio-manager")
        time.sleep(3)
        a = self.shot("playing-1")
        time.sleep(1)
        b = self.shot("playing-2")
        self.check(colours(a) > 40, "the clip's picture is shown", "%d colours" % colours(a))
        self.check(differ(a, b) > 2000, "the picture moves", "%d pixels changed" % differ(a, b))
        self.qmp.keys("spc")
        time.sleep(2.5)            # the "paused" OSD message has come and gone
        p1 = self.shot("paused-1")
        time.sleep(1.5)
        p2 = self.shot("paused-2")
        self.check(differ(p1, p2) < 200, "Space pauses it", "%d pixels changed" % differ(p1, p2))
        self.qmp.keys("spc")
        time.sleep(1.5)
        r = self.shot("resumed")
        self.check(differ(p2, r) > 2000, "Space again resumes it", "%d pixels changed" % differ(p2, r))
        self.qmp.keys("right")
        time.sleep(1)
        log = self.serial()
        self.check("User process crash" not in log and "Unknown Instruction" not in log, "nothing crashed")
        self.qmp.keys("q")
        m = self.wait_serial(r"MPVEXIT rc=(\d+)", 30)
        self.check(bool(m) and m.group(1) == "0", "q quits and mpv exits with status 0",
                   m.group(0) if m else "no exit")


if __name__ == "__main__":
    sys.exit(MpvCheck(main_args()).run())
