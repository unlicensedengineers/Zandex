#!/usr/bin/env python3
"""Checks the hello app's run (run-hello.sh): the [ehello] lines in the serial
log, in order, each within its time, and a screendump with the window's blue.
Prints [ehcheck] lines and a SCORE line; exits 0 only with fail=0."""
import os, re, sys, time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "netsurf-suite"))
import drive  # noqa: E402  (Qmp, Image)

out = os.environ["OUT_DIR"]
serial = os.path.join(out, "serial.log")
results = []

def text():
    try:
        return open(serial, errors="replace").read()
    except OSError:
        return ""

def check(ok, name, detail=""):
    results.append(ok)
    print(f"[ehcheck] {'PASS' if ok else 'FAIL'} {name}" + (f" ({detail})" if detail else ""), flush=True)

def wait(pattern, seconds):
    end = time.time() + seconds
    while time.time() < end:
        m = re.search(pattern, text())
        if m:
            return m
        if "User process crash" in text():
            return None
        time.sleep(1)
    return None

t0 = time.time()
steps = [
    (r"\[ehello\] main started: (.*)", "main process starts", 300),
    (r"\[ehello\] ready", "app ready", 120),
    (r"\[ehello\] loaded: (.*)", "page loaded", 180),
    (r"\[ehello\] renderer ready: (.*)", "preload + IPC from the page", 60),
    (r"\[ehello\] executeJavaScript: 3", "executeJavaScript", 60),
]
for pattern, name, secs in steps:
    m = wait(pattern, secs)
    check(bool(m), name, (m.group(1)[:120] if m and m.groups() else "") + f" t={int(time.time()-t0)}s")
    if not m:
        break

if all(results):
    time.sleep(3)
    image = drive.Qmp(os.path.join(out, "qmp.sock")).screendump(os.path.join(out, "hello.ppm"))
    blue, box = image.find((0x30, 0x60, 0xd0))
    check(blue > 100000, "window drawn (the page's blue on screen)", f"{blue} pixels in {box}")
    m = wait(r"\[ehello\] will quit", 60)
    check(bool(m), "app quits")
    m = wait(r"\[crtest\] shell ended (\d+)", 60)
    check(bool(m) and m.group(1) == "0", "electron exits 0", m.group(1) if m else "none")

check("User process crash" not in text(), "no process crashed")
for line in text().splitlines():
    if "[ehello]" in line or "zandex:" in line or "FATAL" in line or "ERROR:" in line:
        print("  " + line[:200])
fail = results.count(False)
print(f"[ehcheck] SCORE pass={results.count(True)} total={len(results)} fail={fail}")
sys.exit(0 if fail == 0 else 1)
