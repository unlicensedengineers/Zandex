#!/usr/bin/env python3
"""A first look at a program on the desktop (run-desktop.sh's COMMAND): waits
for it to start, then a screendump every STEP seconds (default 20) for WAIT
seconds (default 120), cr-N-tK.ppm in $OUT_DIR, and the serial log's errors,
crashes and window lines."""
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import desktop_check  # noqa: E402

c = desktop_check.Check(desktop_check.Args)
c.qmp = desktop_check.drive.Qmp(desktop_check.Args.qmp)
c.wait(lambda: "[crtest] shell started" in c.serial(), 300, 2)
start = time.time()
wait, step = int(os.environ.get("WAIT", "120")), int(os.environ.get("STEP", "20"))
while time.time() - start < wait:
    time.sleep(step)
    c.shot("t%d" % int(time.time() - start))
    if "[crtest] shell ended" in c.serial():
        break
pattern = re.compile(r"ERROR|FATAL|Check failed|crash|\[crtest\]|window id=|User process|\[signal\]|\[hang\]")
for line in c.serial().splitlines():
    if pattern.search(line):
        print(line[:240])
