#!/usr/bin/env python3
"""Works Ladybird on the desktop like a user (tools/ladybird-port/run-ui-suite.sh):
relative USB mouse and keys over QMP, pages from an HTTP server here (10.0.2.2
in the guest), screendumps and the server's requests as evidence. Each page
shows a colour of its own, and scripts change it when something worked.

Prints "[lbdrive] PASS|FAIL ..." lines and a SCORE line; exits 0 if all passed."""
import http.server
import os
import re
import sys
import threading
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "netsurf-suite"))
import drive  # noqa: E402  (Qmp, Image)

PORT = int(os.environ.get("LB_PORT", "18190"))
OUT = os.environ["OUT_DIR"]

BASE = (0x11, 0x55, 0x99)      # page A's band
LINK = (0x83, 0x38, 0xec)      # its link, a block
FIELD = (0xfe, 0xfe, 0x00)     # its text field's marker
BUTTON = (0x00, 0xaa, 0x77)    # its button
TYPED = (0x12, 0x34, 0x56)     # shown once "hello 5" was typed
ALERTED = (0x65, 0x43, 0x21)   # once the alert was answered
CHOSEN = (0xab, 0xcd, 0xef)    # once the second option was chosen
BOTTOM = (0xe7, 0x6f, 0x51)    # far below
RIGHT = (0x2a, 0x9d, 0x8f)     # at the right edge
PAGE_B = (0xff, 0xbe, 0x0b)
PAGE_C = (0x3a, 0x86, 0xff)
FS_BUTTON = (0x9b, 0x5d, 0xe5)  # page F's button: requestFullscreen()
FS_ON = (0x06, 0xd6, 0xa0)      # its page while it holds fullscreen
FS_OFF = (0xef, 0x47, 0x6f)     # and once it left
P_FIELD = (0x2b, 0x2d, 0x42)    # page P's marker beside its fields
P_TEXT = (0x8d, 0x99, 0xae)     # the second field got the first's text by paste
P_IMAGE = (0xd9, 0x04, 0x29)    # a pasted PNG (a screenshot) reached the page as a file


def css(c):
    return "#%02x%02x%02x" % c


PAGES = {
    "/a.html": """<!doctype html><title>Page A</title><style>
body{margin:0;background:#fff;font:16px sans-serif}
div,a,button,input,select{position:absolute;box-sizing:border-box;border:0;margin:0}
</style>
<div style="left:0;top:0;width:200px;height:40px;background:%(base)s"></div>
<div style="right:0;top:0;width:40px;height:40px;background:%(right)s"></div>
<a href="/b.html" style="left:20px;top:60px;width:120px;height:40px;background:%(link)s"></a>
<div style="left:20px;top:120px;width:20px;height:40px;background:%(field)s"></div>
<input id=i style="left:60px;top:120px;width:200px;height:40px;background:#eee;font-size:20px"
 oninput="if(this.value=='hello 5')t.style.background='%(typed)s'">
<button style="left:20px;top:180px;width:120px;height:40px;background:%(button)s"
 onclick="alert('Is this on?');t2.style.background='%(alerted)s'"></button>
<select id=s style="left:160px;top:180px;width:160px;height:40px;background:#ddd"
 onchange="if(this.value=='two')t3.style.background='%(chosen)s'"><option>one<option>two<option>three</select>
<div id=t style="left:300px;top:60px;width:60px;height:40px;background:#888"></div>
<div id=t2 style="left:380px;top:60px;width:60px;height:40px;background:#888"></div>
<div id=t3 style="left:460px;top:60px;width:60px;height:40px;background:#888"></div>
<div style="left:0;top:3000px;width:100px;height:60px;background:%(bottom)s"></div>""" % {
        "base": css(BASE), "right": css(RIGHT), "link": css(LINK), "field": css(FIELD), "typed": css(TYPED),
        "button": css(BUTTON), "alerted": css(ALERTED), "chosen": css(CHOSEN), "bottom": css(BOTTOM)},
    "/b.html": "<!doctype html><title>Page B</title><body style='margin:0;background:%s'>" % css(PAGE_B),
    "/c.html": "<!doctype html><title>Page C</title><body style='margin:0;background:%s'>" % css(PAGE_C),
    "/p.html": """<!doctype html><title>Page P</title><style>
body{margin:0;background:#fff}
div,input{position:absolute;box-sizing:border-box;border:0;margin:0}
</style>
<div style="left:0;top:0;width:20px;height:160px;background:%(field)s"></div>
<input id=a style="left:40px;top:20px;width:240px;height:40px;background:#eee;font-size:20px" value="clip me 7">
<input id=b style="left:40px;top:90px;width:240px;height:40px;background:#eee;font-size:20px"
 oninput="if(this.value=='clip me 7')t.style.background='%(text)s'">
<div id=t style="left:300px;top:20px;width:60px;height:40px;background:#888"></div>
<div id=u style="left:380px;top:20px;width:60px;height:40px;background:#888"></div>
<script>document.addEventListener('paste', e => {
  const files = e.clipboardData ? e.clipboardData.files : [];
  if (files.length && files[0].type == 'image/png' && files[0].size > 1000) u.style.background = '%(image)s';
});</script>""" % {"field": css(P_FIELD), "text": css(P_TEXT), "image": css(P_IMAGE)},
    "/f.html": """<!doctype html><title>Page F</title><body style="margin:0;background:#fff">
<button id=b style="position:absolute;left:20px;top:20px;width:160px;height:60px;border:0;background:%(button)s"
 onclick="document.documentElement.requestFullscreen()"></button>
<script>document.onfullscreenchange = () => document.body.style.background =
  document.fullscreenElement ? '%(on)s' : '%(off)s';</script>""" % {
        "button": css(FS_BUTTON), "on": css(FS_ON), "off": css(FS_OFF)},
}
REQUESTS = []


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        REQUESTS.append(self.path)
        body = PAGES.get(self.path)
        self.send_response(200 if body else 404)
        data = (body or "no").encode()
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def log_message(self, *args):
        pass


class Ui(drive.Drive):
    QCODES = {" ": ("spc",), ":": ("shift", "semicolon"), "/": ("slash",), ".": ("dot",), "-": ("minus",)}

    def __init__(self):
        self.qmp = None
        self.start = time.time()
        self.passed = self.total = self.shot_no = 0
        self.pointer = None

    def check(self, ok, what, detail=""):
        self.total += 1
        self.passed += bool(ok)
        print("[lbdrive] %s %s (%st=%.0fs)" % ("PASS" if ok else "FAIL", what, detail + ", " if detail else "",
                                               time.time() - self.start), flush=True)
        if not ok:
            self.shot("fail")
        return ok

    def serial(self):
        with open(OUT + "/serial.log", "rb") as f:
            return f.read().decode("latin-1")

    def shot(self, tag):
        self.shot_no += 1
        return self.qmp.screendump("%s/ui%02d-%s.ppm" % (OUT, self.shot_no, tag))

    def find(self, rgb, least=200):
        image = self.qmp.screendump(OUT + "/ui.ppm")
        count, box = image.find(rgb)
        return box if count >= least else None

    def shown(self, rgb, timeout=20, least=200):
        return self.wait(lambda: self.find(rgb, least), timeout, 0.5)

    def middle(self, box):
        return (box[0] + box[2]) // 2, (box[1] + box[3]) // 2

    def wheel(self, name, times):
        for _ in range(times):
            for down in (True, False):
                self.qmp.cmd("input-send-event", events=[{"type": "btn", "data": {"down": down, "button": name}}])
            time.sleep(0.1)

    def window(self):
        found = re.findall(r"\[graphics\.compositor\] window id=\d+ x=(\d+) y=(\d+) w=(\d+) h=(\d+) title=[^\n]*Ladybird", self.serial())
        return tuple(int(v) for v in found[-1]) if found else None

    def use_usb_mouse(self):
        for m in self.qmp.cmd("query-mice"):
            if "USB" in m["name"] or "usb" in m["name"]:
                self.qmp.cmd("human-monitor-command", **{"command-line": "mouse_set %d" % m["index"]})

    def run(self):
        self.qmp = drive.Qmp(OUT + "/qmp.sock")
        if not self.check(self.wait(self.window, 120), "the browser's window opens"):
            return
        x, y, w, h = self.window()
        self.use_usb_mouse()
        time.sleep(4)
        if not self.find(BASE):
            # The first run's welcome tab is in front: the page is in the other.
            self.qmp.keys("ctrl", "tab")
        self.check(self.shown(BASE, 60), "page A is fetched and drawn", "requests %s" % REQUESTS)
        self.check("/a.html" in REQUESTS, "over HTTP")
        before = self.find(RIGHT)
        self.shot("a")

        box = self.find(FIELD)
        if self.check(box, "the text field is there"):
            self.click(box[2] + 60, self.middle(box)[1])
            self.type_text("hello 5")
            self.check(self.shown(TYPED, 10), "typing into it reaches the page's script")

        box = self.find(BUTTON)
        if self.check(box, "the button is there"):
            self.click(*self.middle(box))
            time.sleep(1.5)
            self.shot("alert")
            self.check(not self.find(ALERTED), "its alert is waiting")
            self.qmp.keys("ret")
            self.check(self.shown(ALERTED, 10), "and Enter answers it")
            self.click(box[2] + 40, self.middle(box)[1])   # the <select> beside it
            time.sleep(1.5)
            self.shot("select")
            self.qmp.keys("down")
            time.sleep(0.3)
            self.qmp.keys("ret")
            self.check(self.shown(CHOSEN, 10), "an option is chosen with the keyboard")

        self.point(x + w // 2, y + h // 2 + 60)
        self.wheel("wheel-down", 40)
        self.check(self.shown(BOTTOM, 10), "the wheel scrolls to the bottom")
        self.wheel("wheel-up", 60)
        self.check(self.shown(BASE, 10), "and back to the top")

        box = self.find(LINK)
        if self.check(box, "the link is there"):
            self.click(*self.middle(box))
            self.check(self.shown(PAGE_B, 20, 10000) and "/b.html" in REQUESTS, "clicking it loads page B")
            self.qmp.keys("alt", "left")
            self.check(self.shown(BASE, 20), "Alt+Left goes back to page A")
            self.qmp.keys("alt", "right")
            self.check(self.shown(PAGE_B, 20, 10000), "Alt+Right forward to page B")

        self.qmp.keys("ctrl", "l")
        time.sleep(0.5)
        self.type_text("http://10.0.2.2:%d/c.html" % PORT)
        self.qmp.keys("ret")
        self.check(self.shown(PAGE_C, 20, 10000) and "/c.html" in REQUESTS, "an address typed after Ctrl+L loads page C")
        self.shot("c")

        self.qmp.keys("ctrl", "t")
        self.check(self.wait(lambda: not self.find(PAGE_C, 10000), 15), "Ctrl+T opens a new tab")
        self.shot("newtab")
        self.qmp.keys("ctrl", "w")
        self.check(self.shown(PAGE_C, 15, 10000), "Ctrl+W closes it and shows page C again")

        # The clipboard (the kernel's, shared by every program): a field's text
        # copied with Ctrl+C and pasted into another with Ctrl+V; then a
        # screenshot (PrintScreen puts it on the clipboard) pasted into the
        # page, which gets it as a PNG file, as a chat's message box would.
        self.qmp.keys("ctrl", "l")
        time.sleep(0.5)
        self.type_text("http://10.0.2.2:%d/p.html" % PORT)
        self.qmp.keys("ret")
        box = self.shown(P_FIELD, 20)
        if self.check(box, "page P is there"):
            self.click(box[2] + 140, box[1] + 40)          # field a
            self.qmp.keys("ctrl", "a")
            time.sleep(0.3)
            self.qmp.keys("ctrl", "c")
            time.sleep(0.5)
            self.click(box[2] + 140, box[1] + 110)         # field b
            self.qmp.keys("ctrl", "v")
            self.check(self.shown(P_TEXT, 10), "Ctrl+C in one field and Ctrl+V in another, through the system clipboard")
            shots = self.serial().count("screenshot copied to the clipboard")
            self.qmp.keys("print")
            self.check(self.wait(lambda: self.serial().count("screenshot copied to the clipboard") > shots, 30),
                       "PrintScreen puts a screenshot on the clipboard")
            self.click(box[2] + 140, box[1] + 110)
            self.qmp.keys("ctrl", "v")
            self.check(self.shown(P_IMAGE, 15), "Ctrl+V gives the page the screenshot as an image/png file")
            self.shot("pasted")

        # Fullscreen: the page asks (a click gives it the user activation it
        # needs), the compositor puts the window over the whole screen, the
        # page hears it; Escape leaves. Then F11 and F11 again.
        self.qmp.keys("ctrl", "l")
        time.sleep(0.5)
        self.type_text("http://10.0.2.2:%d/f.html" % PORT)
        self.qmp.keys("ret")
        box = self.shown(FS_BUTTON, 20)
        if self.check(box, "page F's fullscreen button is there"):
            screen = self.qmp.screendump(OUT + "/ui.ppm")
            self.click(*self.middle(box))
            on = self.shown(FS_ON, 20, 10000)
            self.shot("fullscreen")
            self.check(on and on[0] == 0 and on[1] == 0 and on[2] >= screen.width - 2 and on[3] >= screen.height - 2
                       and "fullscreen window id=" in self.serial(),
                       "requestFullscreen(): the page covers the whole screen", "page box %s" % (on,))
            self.qmp.keys("esc")
            self.check(self.shown(FS_OFF, 20, 10000) and "windowed again id=" in self.serial(),
                       "Escape leaves it, and the page hears it")
            self.shot("fullscreen-left")
        self.qmp.keys("f11")
        self.check(self.wait(lambda: self.serial().count("fullscreen window id=") >= 2, 15), "F11 makes the window fullscreen")
        self.qmp.keys("f11")
        self.check(self.wait(lambda: self.serial().count("windowed again id=") >= 2, 15), "and F11 again leaves it")
        time.sleep(1)

        self.qmp.keys("ctrl", "l")
        time.sleep(0.5)
        self.type_text("http://10.0.2.2:%d/a.html" % PORT)
        self.qmp.keys("ret")
        self.check(self.shown(BASE, 20), "page A again")
        # The maximize button: the second of three 46 px controls.
        self.click(x + w - 46 - 23, y + 20)
        after = self.wait(lambda: (lambda b: b if b and before and b[2] != before[2] else None)(self.find(RIGHT)), 15)
        self.check(after, "maximizing lays the page out again", "right edge %s -> %s" % (before and before[2], after and after[2]))
        self.shot("maximized")

        # Close: the third control, now at the screen's right edge.
        image = self.qmp.screendump(OUT + "/ui.ppm")
        self.click(image.width - 8 - 23, 8 + 20)
        self.check(self.wait(lambda: "[lbtest] browser ended 0" in self.serial(), 30), "the close button ends the browser")
        serial = self.serial()
        self.check("User process crash" not in serial and "CRASH" not in serial and "KERNEL PANIC" not in serial, "nothing crashed")

    def score(self):
        print("[lbdrive] SCORE pass=%d total=%d fail=%d" % (self.passed, self.total, self.total - self.passed), flush=True)
        return 0 if self.total and self.passed == self.total else 1


if __name__ == "__main__":
    server = http.server.ThreadingHTTPServer(("0.0.0.0", PORT), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    ui = Ui()
    try:
        ui.run()
    finally:
        code = ui.score()
    sys.exit(code)
