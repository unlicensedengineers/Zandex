#!/usr/bin/env python3
"""SDL2's Vulkan on Zandex (SDL_VK=1 tools/run-sdl-check.sh).

Boots the desktop with a disk whose /autorun.sh starts /sdltest/sdl-vk-check
(tools/sdl-port/sdl_vk_check.c): an SDL_WINDOW_VULKAN window, its
VK_INSTANTOS_surface, a swapchain and 180 cleared frames. QEMU has no Vulkan
device, so there SDL must make the window and its surface through the system's
loader and anv's WSI and find no device ("SDLVK novulkan"); on the PC (anv)
it must present every frame ("SDLVK ok").

  python3 vk_check.py --iso ISO --disk DISK --out OUT_DIR
"""
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from check import Check, main_args  # noqa: E402


class VkCheck(Check):
    name = "sdl-vk-check"

    def body(self):
        m = self.wait_serial(r"SDLVK (novulkan|ok|fail)[^\n]*", 300)
        log = self.serial()
        for line in re.findall(r"SDLVK [^\n]*", log):
            print("  " + line.strip(), flush=True)
        if not self.check(bool(m), "sdl-vk-check reports", "no SDLVK line"):
            return
        kind = m.group(1)
        if kind == "novulkan":
            made = "SDLVK surface made" in log
            self.check(made or "VK_INSTANTOS_surface" in m.group(0),
                       "without a GPU: SDL's Vulkan window and VK_INSTANTOS_surface, then no device to present",
                       ("surface made; " if made else "") + m.group(0).strip())
        else:
            self.check(kind == "ok", "a Vulkan window presents 180 frames through SDL", m.group(0).strip())
        e = self.wait_serial(r"SDLVKEXIT (\d+)", 60)
        self.check(bool(e) and e.group(1) == ("2" if kind == "novulkan" else "0"), "the program exits cleanly",
                   e.group(0) if e else "no exit line")
        time.sleep(2)
        crashes = self.serial().count("User process crash")
        self.check(crashes == 0, "no process crashed", "%d" % crashes)


if __name__ == "__main__":
    sys.exit(VkCheck(main_args()).run())
