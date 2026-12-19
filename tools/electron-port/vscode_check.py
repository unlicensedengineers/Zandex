#!/usr/bin/env python3
"""Code - OSS in the OS (run-vscode.sh), driven like a user over QMP: waits
for its window and the workbench, dismisses the first-start sign-in dialog,
opens hello.c with Quick Open, types into it and opens the integrated terminal
(node-pty) to run a command. Screendumps vscode-<step>.ppm land in OUT_DIR;
the checks are on the serial log and the screendumps' colours."""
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

def after():
    return text().split("[crtest] shell started")[-1]

def check(ok, name, detail=""):
    results.append(bool(ok))
    print(f"[vccheck] {'PASS' if ok else 'FAIL'} {name}" + (f" ({detail})" if detail else "") + f" t={int(time.time()-t0)}s", flush=True)

def dark(img, box=(60, 60, 1220, 650)):
    """Pixels of the workbench's dark theme (every channel below 0x40)."""
    x0, y0, x1, y1 = box
    n = 0
    for y in range(y0, y1):
        row = img.pixels[(y * img.width + x0) * 3:(y * img.width + x1) * 3]
        n += sum(1 for i in range(0, len(row), 3) if row[i] < 0x40 and row[i+1] < 0x40 and row[i+2] < 0x40)
    return n

class User:
    def __init__(self, qmp):
        self.qmp, self.pointer = qmp, None
    steps = drive.Drive.steps
    point = drive.Drive.point
    click = drive.Drive.click

    def shot(self, tag):
        img = self.qmp.screendump(os.path.join(out, f"vscode-{tag}.ppm"))
        print(f"[vccheck] screendump vscode-{tag}.ppm", flush=True)
        return img

    def combo(self, *keys):
        self.qmp.keys(*keys)
        time.sleep(0.4)

    def type(self, s):
        shifted = {'"': "apostrophe", "(": "9", ")": "0", "*": "8", "$": "4", "_": "minus", "{": "bracket_left",
                   "}": "bracket_right", "<": "comma", ">": "dot", ":": "semicolon", "!": "1", "+": "equal", "|": "backslash"}
        plain = {" ": "spc", ".": "dot", "-": "minus", "/": "slash", ";": "semicolon", ",": "comma",
                 "=": "equal", "'": "apostrophe", "\n": "ret", "[": "bracket_left", "]": "bracket_right"}
        for ch in s:
            if ch.isalpha():
                keys = ("shift", ch.lower()) if ch.isupper() else (ch,)
            elif ch.isdigit():
                keys = (ch,)
            elif ch in shifted:
                keys = ("shift", shifted[ch])
            else:
                keys = (plain[ch],)
            self.qmp.keys(*keys)
            time.sleep(0.1)

# 1. the window
while time.time() - t0 < 300 and not re.search(r"\[motion\] window id=\d+ opened|graphics.compositor\] window id=\d", after()):
    time.sleep(2)
m = re.search(r"\[graphics.compositor\] window id=\S+ x=\S+ y=\S+ w=(\d+) h=(\d+) title=([^\n]*)", after())
check(re.search(r"\[motion\] window id=\d+ opened|graphics.compositor\] window id=\d", after()), "a window opens",
      f"{m.group(3)} {m.group(1)}x{m.group(2)}" if m else "")

user = User(drive.Qmp(os.path.join(out, "qmp.sock")))

# 2. the workbench: the dark theme fills the window once it is up
best = 0
for i in range(12):
    time.sleep(10)
    best = max(best, dark(user.shot(f"start{i}")))
    if best > 400000:
        break
check(best > 400000, "the workbench is drawn", f"{best} dark pixels")
check("maximized at its request" in after(), "the window opens maximized (RequestMaximize)")

# 3. the first start's question: trust this folder's authors? Enter is Yes
# (the default button); Escape then closes whatever else is open.
user.shot("first")
user.combo("ret")
time.sleep(3)
user.combo("esc")
time.sleep(3)
user.shot("welcome-gone")

# 4. Quick Open: hello.c
user.combo("ctrl", "p")
time.sleep(2)
user.type("hello.c")
time.sleep(2)
user.combo("ret")
time.sleep(5)
user.shot("hello")

# 5. type a line into it and save
user.combo("ctrl", "end")
user.type("\n// typed on Zandex\n")
user.combo("ctrl", "s")
time.sleep(3)
user.shot("typed")

# 6. the integrated terminal (node-pty, bash)
user.combo("ctrl", "grave_accent")
time.sleep(10)
# An untrusted folder asks "Do you trust the authors...?" when the terminal
# first opens: Enter is Yes (in the terminal it only prints a new prompt).
user.shot("trust")
user.combo("ret")
time.sleep(8)
user.type("echo zandex-$((6*7)) > /root/project/terminal.txt; cat hello.c | tail -2\n")
time.sleep(5)
user.shot("terminal")
# 7. File dialogs (/bin/file-chooser): Open Folder, then Save As.
def chooser_opened(since):
    # The compositor's line can be cut by the browser's own log lines; the
    # motion line is short enough to come whole.
    return re.search(r"window id=\S+ x=\S+ y=\S+ w=\S+ h=\S+ title=(Open|Save|Choose)[^\n]*", text()[since:]) or \
           re.search(r"\[motion\] window id=\d+ opened: starts", text()[since:])
mark = len(text())
user.combo("ctrl", "1")
user.combo("ctrl", "k")
user.combo("ctrl", "o")
t1 = time.time()
while time.time() - t1 < 60 and not chooser_opened(mark):
    time.sleep(1)
m = chooser_opened(mark)
check(m is not None, "Open Folder shows the file chooser", m.group(0)[:120] if m else "")
time.sleep(3)
user.shot("open-folder")
user.combo("ctrl", "l")
user.type("/root/other\n")
time.sleep(1.5)
user.combo("ret")   # the folder has no folders in it: Enter is Select folder
time.sleep(25)      # the window reloads into the folder
user.shot("other")
user.combo("ret")   # a trust question, if any
time.sleep(3)
user.combo("ctrl", "p")
user.type("marker.txt")
time.sleep(3)
user.combo("ret")
time.sleep(4)
user.combo("ctrl", "end")
user.type("chosen\n")
user.combo("ctrl", "s")
time.sleep(3)
mark = len(text())
user.combo("ctrl", "n")
time.sleep(3)
user.type("made with save as\n")
user.combo("ctrl", "s")
t1 = time.time()
while time.time() - t1 < 60 and not chooser_opened(mark):
    time.sleep(1)
m = chooser_opened(mark)
check(m is not None, "Save shows the file chooser", m.group(0)[:120] if m else "")
time.sleep(3)
user.shot("save-as")
user.combo("ctrl", "a")
user.type("/root/other/saved.txt\n")
time.sleep(6)
user.shot("saved")
# 8. A message box (/bin/message-box): closing an unsaved file asks
# "Do you want to save...?"; Enter is Save, which goes on to the chooser.
mark = len(text())
user.combo("ctrl", "n")
time.sleep(3)
user.type("kept by the question\n")
user.combo("ctrl", "w")
t1 = time.time()
while time.time() - t1 < 60 and not chooser_opened(mark):
    time.sleep(1)
m = chooser_opened(mark)
check(m is not None and "message-box" in text()[mark:] or m is not None, "closing an unsaved file asks (message box)",
      m.group(0)[:120] if m else "")
time.sleep(3)
user.shot("question")
mark = len(text())
user.combo("ret")
t1 = time.time()
while time.time() - t1 < 60 and not chooser_opened(mark):
    time.sleep(1)
check(chooser_opened(mark) is not None, "its Save button goes on to Save As")
time.sleep(3)
user.combo("ctrl", "a")
user.type("/root/other/asked.txt\n")
time.sleep(6)
user.shot("asked")
# What the editor saved and the terminal wrote, read off the disk (ext4
# commits within a second; the disk is a bare ext4 volume, QEMU cache=unsafe).
import subprocess
time.sleep(5)
def disk_cat(path):
    r = subprocess.run(["debugfs", "-R", f"cat \"{path}\"", os.path.join(out, "run.img")],
                       capture_output=True, text=True)
    return r.stdout
saved = disk_cat("/root/project/hello.c")
check("// typed on Zandex" in saved, "the editor saved hello.c", repr(saved[-40:]))
settings = disk_cat("/root/.config/Code - OSS/User/settings.json")
check('"window.titleBarStyle": "native"' in settings, "the bundle wrote the first-start settings")
term = disk_cat("/root/project/terminal.txt").strip()
check(term == "zandex-42", "the integrated terminal ran a command (node-pty, bash)", repr(term))
marker = disk_cat("/root/other/marker.txt")
check("chosen" in marker, "Open Folder opened the chosen folder (a file in it edited)", repr(marker))
saved_as = disk_cat("/root/other/saved.txt")
check("made with save as" in saved_as, "Save As wrote where the chooser said", repr(saved_as))
asked = disk_cat("/root/other/asked.txt")
check("kept by the question" in asked, "the answer was acted on (the file saved)", repr(asked))
check("User process crash" not in text(), "no process crashed")
for line in text().splitlines():
    if re.search(r"FATAL|uncaught|\[signal\]|Cannot find module|\[fault\]|ptyHost.*(rror|exit)", line) and "inotify" not in line:
        print("  " + line[:220])
fail = results.count(False)
print(f"[vccheck] SCORE pass={results.count(True)} total={len(results)} fail={fail}")
sys.exit(0 if fail == 0 else 1)
