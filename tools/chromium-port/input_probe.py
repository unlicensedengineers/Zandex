#!/usr/bin/env python3
"""A probe for content_shell's input on the desktop (run-desktop.sh's COMMAND,
with PROGRAM_ARGV on /cr/input.html and INSTANTOS_OZONE_LOG=1): clicks the
page, turns the wheel, types and presses End, then prints what the platform
dispatched and what the page saw (its INPUT console lines)."""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import desktop_check  # noqa: E402

c = desktop_check.Check(desktop_check.Args)
c.qmp = desktop_check.drive.Qmp(desktop_check.Args.qmp)
c.wait(lambda: "INPUT ready" in c.serial(), int(os.environ.get("WAIT", "300")), 2)
win = c.wait(c.window, 60, 2) or (48, 8, 800, 595)   # a log line may be cut by another
print("window", win, flush=True)
x, y, w, h = win
c.use_usb_mouse()
time.sleep(2)
mark = len(c.serial())
c.click(x + 200, y + 40 + 60)               # the page's top band
time.sleep(1)
c.shot("before")
c.wheel(True, 3)
time.sleep(3)
c.shot("wheel")
c.click(x + 400, y + 40 + 100)              # the text field
c.type_text("abc")
c.qmp.keys("end")
time.sleep(2)
c.shot("probe")
for line in c.serial()[mark:].splitlines():
    if "instantos:" in line or "INPUT" in line:
        print(line[:200])
