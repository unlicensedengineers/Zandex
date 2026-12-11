#!/usr/bin/env python3
"""OpenTyrian (SDL2) played in QEMU (tools/run-game-check.sh GAME=opentyrian).

The window opens, the title screen is drawn and its music plays through
audio-manager; Enter goes through the menus into a one-player game (the
defaults), the ship flies with the arrow keys and fires with Space, and the
picture moves. Screendumps go to --out.
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from freedoom_check import GameCheck, colours, differ, main_args  # noqa: E402


class OpenTyrianCheck(GameCheck):
    name = "opentyrian-check"

    def body(self):
        if not self.opened():
            return
        time.sleep(8)
        title = self.shot("title")
        self.check(colours(title) > 40, "the title screen is drawn", "%d colours" % colours(title))
        # Enter through: start game, one player, full game, episode, difficulty
        for _ in range(6):
            self.qmp.keys("ret")
            time.sleep(1.5)
        time.sleep(3)
        g0 = self.shot("playing")
        self.qmp.key("spc", True)
        self.qmp.key("left", True)
        time.sleep(1.2)
        self.qmp.key("left", False)
        self.qmp.key("up", True)
        time.sleep(0.8)
        self.qmp.key("up", False)
        self.qmp.key("spc", False)
        g1 = self.shot("flown")
        d = differ(g0, g1)
        self.check(d > 5000, "the game moves under the keys", "%d pixels changed" % d)
        self.check(differ(title, g1) > 20000, "the menus led into the game")
        self.check(bool(self.wait_serial(r"\[audio\] stream opened", 60)), "its sound goes to audio-manager")
        log = self.serial()
        self.check("User process crash" not in log and "Unknown Instruction" not in log, "nothing crashed")


if __name__ == "__main__":
    sys.exit(OpenTyrianCheck(main_args()).run())
