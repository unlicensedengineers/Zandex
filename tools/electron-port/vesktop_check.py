#!/usr/bin/env python3
"""Vesktop in the OS (run-vesktop.sh), driven like a user over QMP: waits for
its window, gets through its first-start window, and waits for Discord's
sign-in page (from discord.com, over the internet), told by its blurple.
Nobody signs in. Screendumps vesktop-<step>.ppm land in OUT_DIR."""
import os, re, sys, time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "netsurf-suite"))
import drive  # noqa: E402

out = os.environ["OUT_DIR"]
serial = os.path.join(out, "serial.log")
results = []
t0 = time.time()

def text():
    try:
        return open(serial, errors="replace").read()
    except OSError:
        return ""

def check(ok, name, detail=""):
    results.append(bool(ok))
    print(f"[vkcheck] {'PASS' if ok else 'FAIL'} {name}" + (f" ({detail})" if detail else "") + f" t={int(time.time()-t0)}s", flush=True)

def blurple(img):
    """Pixels of Discord's brand colour #5865f2 (give or take)."""
    n = 0
    p = img.pixels
    for i in range(0, len(p), 3):
        if abs(p[i] - 0x58) < 24 and abs(p[i+1] - 0x65) < 24 and abs(p[i+2] - 0xf2) < 24:
            n += 1
    return n

qmp = drive.Qmp(os.path.join(out, "qmp.sock"))
def shot(tag):
    img = qmp.screendump(os.path.join(out, f"vesktop-{tag}.ppm"))
    print(f"[vkcheck] screendump vesktop-{tag}.ppm", flush=True)
    return img

def windows():
    return re.findall(r"\[motion\] window id=(\d+) opened: starts", text())

while time.time() - t0 < 300 and not windows():
    time.sleep(2)
check(windows(), "a window opens", ",".join(windows()))
time.sleep(20)
shot("first")
check("Vesktop Setup" not in text(), "the first start skips the setup window (the launcher's answers)")
best, n = 0, 0
while time.time() - t0 < 420:
    time.sleep(15)
    n += 1
    img = shot(f"wait{n}")
    best = max(best, blurple(img))
    if best > 3000:
        break
check(best > 3000, "Discord's sign-in page is drawn (from discord.com)", f"{best} blurple pixels")
check("User process crash" not in text(), "no process crashed")
for line in text().splitlines():
    if re.search(r"FATAL|uncaught|\[signal\]|Cannot find module|\[fault\]|Failed to load", line):
        print("  " + line[:220])
fail = results.count(False)
print(f"[vkcheck] SCORE pass={len(results)-fail} total={len(results)} fail={fail}", flush=True)
sys.exit(1 if fail else 0)
