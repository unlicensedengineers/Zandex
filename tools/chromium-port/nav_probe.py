#!/usr/bin/env python3
"""After a typed navigation (to NAV_URL, default file:///cr/input.html), does
the new page get input? Clicks, wheel and keys, then the page's INPUT console
lines and the platform's event log (INSTANTOS_OZONE_LOG=1)."""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import desktop_check  # noqa: E402

c = desktop_check.Check(desktop_check.Args)
c.qmp = desktop_check.drive.Qmp(desktop_check.Args.qmp)
c.wait(lambda: "[crtest] shell started" in c.serial(), 300, 2)
time.sleep(int(os.environ.get("WAIT", "60")))
win = c.window() or (48, 8, 800, 595)
x, y, w, h = win
c.use_usb_mouse()
c.click(x + w // 2, y + 40 + 20)
c.qmp.keys("ctrl", "a")
time.sleep(0.3)
c.type_text(os.environ.get("NAV_URL", "file:///cr/input.html"))
c.qmp.keys("ret")
c.wait(lambda: "INPUT ready" in c.serial(), 60, 2)
time.sleep(3)
mark = len(c.serial())
c.click(x + 200, y + 40 + 60 + 44)
time.sleep(1)
c.wheel(True, 3)
time.sleep(2)
c.type_text("abc")
time.sleep(2)
c.shot("nav")
for line in c.serial()[mark:].splitlines():
    if ("instantos:" in line and "Moved" not in line and "type 2 action 0" not in line) or "INPUT" in line:
        print(line[:200])
