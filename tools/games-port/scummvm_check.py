#!/usr/bin/env python3
"""ScummVM (SDL2) in QEMU (tools/run-game-check.sh GAME=scummvm): the bundle's
wrapper adds Beneath a Steel Sky on the first start and `scummvm sky` runs it.
The window opens, the sound goes to audio-manager, the intro animates, and
Escape skips it into the game, which changes the picture again.
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from freedoom_check import GameCheck, colours, differ, main_args  # noqa: E402


class ScummvmCheck(GameCheck):
    name = "scummvm-check"

    def body(self):
        if not self.opened():
            return
        time.sleep(15)
        a = self.shot("intro-a")
        time.sleep(4)
        b = self.shot("intro-b")
        self.check(colours(a) > 20 or colours(b) > 20, "the game's pictures are drawn",
                   "%d/%d colours" % (colours(a), colours(b)))
        self.check(differ(a, b) > 2000, "the intro moves", "%d pixels changed" % differ(a, b))
        self.qmp.keys("esc")
        time.sleep(6)
        c = self.shot("game")
        self.check(differ(b, c) > 2000, "Escape skips into the game", "%d pixels changed" % differ(b, c))
        self.check(bool(self.wait_serial(r"\[audio\] stream opened", 30)), "its sound goes to audio-manager")
        log = self.serial()
        self.check("User process crash" not in log and "Unknown Instruction" not in log, "nothing crashed")


if __name__ == "__main__":
    sys.exit(ScummvmCheck(main_args()).run())
