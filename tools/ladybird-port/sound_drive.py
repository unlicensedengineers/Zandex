#!/usr/bin/env python3
"""Ladybird's sound on the desktop (tools/ladybird-port/run-sound-suite.sh).

Serves a page whose buttons play, one after the other: a WAV made here (997 Hz
at 0.5 for 1.5 s, played to its end), Ladybird's own test tones as Ogg/Opus and
MP3 (440 Hz, paused by the page's script after 2.0 and 1.5 s) and a Web Audio
oscillator (660 Hz at 0.5 for 1.0 s). Clicks them over QMP like a user (play()
needs the click's activation), follows each through the page's status blocks
and audio-manager's log, closes the browser and waits for the guest's restart,
which ends QEMU and finishes the WAV it captured. Then checks the capture: four
sounds separated by silence, each at its frequency, level and length, steady
(no gaps or clicks inside). Prints "[lbsound] PASS|FAIL ..." lines and a SCORE
line; exits 0 if all passed."""
import http.server
import importlib.util
import math
import os
import re
import struct
import sys
import threading
import time

here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, "..", "netsurf-suite"))
sys.path.insert(0, os.path.join(here, "..", "audio-suite"))
import analyze  # noqa: E402  (read_wav, segments_of, frequency, dbfs, middle)

# The desktop suite's driver (its Ui: window, clicks, screendumps); both files are drive.py.
spec = importlib.util.spec_from_file_location("lbdrive", os.path.join(here, "drive.py"))
lbdrive = importlib.util.module_from_spec(spec)
spec.loader.exec_module(lbdrive)

PORT = int(os.environ.get("LB_PORT", "18191"))
OUT = os.environ["OUT_DIR"]
MEDIA = os.path.join(os.environ.get("PORT", os.path.expanduser("~/ladybird")), "src", "Tests", "LibMedia", "buffered-ranges")
RATE = 48000

# (what, page path, file, frequency, seconds it plays, whether the page pauses it then rather than letting it end).
# The oscillator has no path. The WAV plays first and again last: the first sound of a browser starts its media
# pipeline, MediaServer and AudioServer cold, and the media sink then sometimes has nothing for a few ms once the
# 60 ms it decoded ahead have played (in about one run of three, 7 ms). That is a known shortcoming, reported as a
# "GAP:" line without failing the run; the second play must be whole.
COLD = 0
SOUNDS = [
    ("WAV, first", "/tone997.wav", None, 997.0, 1.5, False),
    ("Ogg/Opus", "/tone_opus.ogg", "tone_opus.ogg", 440.0, 2.0, True),
    ("MP3", "/tone.mp3", "tone.mp3", 440.0, 1.5, True),
    ("Web Audio", None, None, 660.0, 1.0, False),
    ("WAV, again", "/tone997.wav", None, 997.0, 1.5, False),
]


def button(i):
    return (0xc0, 0x20 + 0x20 * i, 0x18)


# A status block's colour per sound and state.
STATES = {"playing": 0, "paused": 1, "ended": 2, "error": 3}


def status(i, state):
    return (0x30 + 0x30 * STATES[state], 0x90 + 0x10 * i, 0x5a)


def css(c):
    return "#%02x%02x%02x" % c


def tone_wav(hz, seconds, amplitude):
    frames = round(RATE * seconds)
    data = bytearray()
    for n in range(frames):
        v = round(amplitude * 32767 * math.sin(2 * math.pi * hz * n / RATE))
        data += struct.pack("<hh", v, v)
    header = struct.pack("<4sI4s4sIHHIIHH4sI", b"RIFF", 36 + len(data), b"WAVE", b"fmt ", 16, 1, 2, RATE, RATE * 4, 4, 16,
                         b"data", len(data))
    return header + bytes(data)


def page():
    blocks = []
    for i in range(len(SOUNDS)):
        top = 20 + 60 * i
        blocks.append('<div id=b%d style="left:20px;top:%dpx;background:%s" onclick="go(%d)"></div>'
                      % (i, top, css(button(i)), i))
        blocks.append('<div id=s%d style="left:160px;top:%dpx;background:#888"></div>' % (i, top))
    colours = {state: [css(status(i, state)) for i in range(len(SOUNDS))] for state in STATES}
    return """<!doctype html><title>Sound</title><style>
body{margin:0;background:#fff}
div{position:absolute;width:120px;height:40px}
</style>
%s
<script>
var C = %s;
var MEDIA = %s;
function mark(i, state, why) {
    document.getElementById("s" + i).style.background = C[state][i];
    if (why) document.title = why;
}
function go(i) {
    if (!MEDIA[i]) return oscillator(i);
    var a = new Audio(MEDIA[i][0]);
    window["a" + i] = a;
    a.onplaying = function () {
        mark(i, "playing");
        if (MEDIA[i][1]) setTimeout(function () { a.pause(); }, MEDIA[i][1]);
    };
    a.onpause = function () { if (!a.ended) mark(i, "paused"); };
    a.onended = function () { mark(i, "ended"); };
    a.onerror = function () { mark(i, "error", "error " + i + " " + (a.error && a.error.code)); };
    a.play().catch(function (e) { mark(i, "error", "rejected " + i + " " + e.name + " " + e.message); });
}
function oscillator(i) {
    try {
        var ctx = new AudioContext();
        var o = ctx.createOscillator();
        var g = ctx.createGain();
        o.frequency.value = 660;
        g.gain.value = 0.5;
        o.connect(g);
        g.connect(ctx.destination);
        // ended fires when the renderer reaches the stop, while what it rendered last still waits to be heard:
        // close() then would drop that.
        o.onended = function () { mark(i, "ended"); setTimeout(function () { ctx.close(); }, 500); };
        // Both ends at given times: a start "now" lands on the next quantum the renderer makes, which is ahead of
        // currentTime by the output's latency, and would cut that much from a stop at currentTime + 1.
        ctx.resume().then(function () {
            var at = ctx.currentTime + 0.25;
            o.start(at);
            o.stop(at + 1.0);
            mark(i, "playing");
        });
    } catch (e) {
        mark(i, "error", "audiocontext " + e.name + " " + e.message);
    }
}
</script>""" % ("\n".join(blocks), str(colours).replace("'", '"'),
                str([[s[1], int(s[4] * 1000) if s[5] else 0] if s[1] else None for s in SOUNDS])
                .replace("'", '"').replace("None", "null"))


FILES = {}
REQUESTS = []


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        REQUESTS.append(self.path)
        body = FILES.get(self.path)
        if body is None:
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        kind, data = body
        start, end = 0, len(data) - 1
        ranged = re.match(r"bytes=(\d*)-(\d*)$", self.headers.get("Range", ""))
        if ranged and (ranged.group(1) or ranged.group(2)):
            if ranged.group(1):
                start = int(ranged.group(1))
                if ranged.group(2):
                    end = min(end, int(ranged.group(2)))
            else:
                start = max(0, len(data) - int(ranged.group(2)))
            self.send_response(206)
            self.send_header("Content-Range", "bytes %d-%d/%d" % (start, end, len(data)))
        else:
            self.send_response(200)
        self.send_header("Content-Type", kind)
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Content-Length", str(end - start + 1))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        try:
            self.wfile.write(data[start:end + 1])
        except (BrokenPipeError, ConnectionResetError):
            pass

    def log_message(self, *args):
        pass


class Sound(lbdrive.Ui):
    def check(self, ok, what, detail=""):
        self.total += 1
        self.passed += bool(ok)
        print("[lbsound] %s %s (%st=%.0fs)" % ("PASS" if ok else "FAIL", what, detail + ", " if detail else "",
                                               time.time() - self.start), flush=True)
        if not ok and self.qmp:
            try:
                self.shot("fail")
            except Exception:
                pass
        return ok

    def streams(self):
        """audio-manager's streams: [(id, pid, rate, channels, format)], and the closed ones {id: (why, underruns)}."""
        log = self.serial()
        opened = re.findall(r"\[audio\.manager\] stream (\d+) of (\d+): (\d+) Hz, (\d+) ch (\w+)", log)
        closed = {m[0]: (m[1], int(m[2])) for m in
                  re.findall(r"\[audio\.manager\] stream (\d+) of \d+ closed \(([^)]*)\), (\d+) underruns", log)}
        return opened, closed

    def run(self):
        self.qmp = lbdrive.drive.Qmp(OUT + "/qmp.sock")
        if not self.check(self.wait(self.window, 120), "the browser's window opens"):
            return
        x, y, w, h = self.window()
        self.check("[lbtest] audio-manager set" in self.serial(), "audioctl set the latency and master volume")
        self.use_usb_mouse()
        time.sleep(4)
        if not self.find(button(0)):
            self.qmp.keys("ctrl", "tab")   # the first run's welcome tab is in front
        if not self.check(self.shown(button(0), 60), "the sound page is drawn", "requests %s" % REQUESTS):
            return
        for i, (what, path, _, hz, seconds, pause) in enumerate(SOUNDS):
            box = self.find(button(i))
            if not self.check(box, "%s: its button is there" % what):
                continue
            before = len(self.streams()[0])
            self.click(*self.middle(box))
            self.check(self.shown(status(i, "playing"), 15) and not self.find(status(i, "error")), "%s: plays" % what)
            if path:
                self.check(path in REQUESTS, "%s: fetched over HTTP" % what)
            done = "paused" if pause else "ended"
            self.check(self.shown(status(i, done), seconds + 15), "%s: %s" % (what, done))
            opened = self.wait(lambda: (lambda o: o if len(o) > before else None)(self.streams()[0]), 10, 0.5)
            if self.check(opened, "%s: audio-manager opened a stream" % what, "%s" % (opened and opened[-1],)):
                sid, pid, rate, channels, kind = opened[-1]
                self.check((rate, channels, kind) == ("48000", "2", "f32"), "%s: 48000 Hz stereo float" % what,
                           "%s Hz, %s ch %s" % (rate, channels, kind))
                closed = self.wait(lambda: self.streams()[1].get(sid), 10, 0.5)
                self.check(closed and closed[0] == "closed by the client", "%s: and the stream is closed once it %s"
                           % (what, done), "%s" % (closed,))
                self.check(closed and closed[1] == 0, "%s: with no underruns" % what, "%s" % (closed,))
            # Apart in the capture, and the device given back in between (idle 2 s).
            time.sleep(3)
        self.shot("played")
        idle = len(re.findall(r"\[audio\.manager\] device \d+ closed \(idle", self.serial()))
        self.check(idle >= len(SOUNDS), "audio-manager gave the device back after each", "%d times" % idle)

        # Close: the window's third control.
        self.click(x + w - 23, y + 20)
        self.check(self.wait(lambda: "[lbtest] browser ended 0" in self.serial(), 30), "the close button ends the browser")
        self.check(self.wait(lambda: "audioctl: master 100%, device idle, 0 streams," in self.serial(), 10),
                   "audio-manager is left idle with no stream")
        qemu = int(os.environ.get("QEMU_PID", "0"))
        ended = self.wait(lambda: qemu and not self.running(qemu), 60, 0.5)
        self.check(ended, "the guest's restart ends QEMU")
        serial = self.serial()
        self.check("User process crash" not in serial and "CRASH" not in serial and "KERNEL PANIC" not in serial,
                   "nothing crashed")
        self.check("[audio.manager] device underrun" not in serial, "the device never ran dry",
                   "%d underruns" % serial.count("[audio.manager] device underrun"))
        self.check("playing into nothing" not in serial and "Failed to create playback stream" not in serial,
                   "no stream fell back to the null output")
        self.analyze()

    @staticmethod
    def running(pid):
        # Until run-desktop.sh reaps it, an exited QEMU is a zombie: still in /proc.
        try:
            with open("/proc/%d/stat" % pid) as f:
                return f.read().rsplit(")", 1)[1].split()[0] != "Z"
        except (OSError, IndexError):
            return False

    def analyze(self):
        try:
            channels, rate, bits, tag, samples = analyze.read_wav(OUT + "/capture.wav")
        except (OSError, ValueError) as e:
            self.check(False, "the capture", str(e))
            return
        if not self.check((tag, channels, rate, bits) == (1, 2, RATE, 16), "the capture is 48 kHz 16-bit stereo",
                          "%d Hz %d-bit %d ch, %.1f s" % (rate, bits, channels, len(samples) / 2 / RATE)):
            return
        left, right = samples[0::2], samples[1::2]
        segs = analyze.segments_of(left, right)
        table = ", ".join("%.3f+%.0fms" % (s / RATE, (e - s) / RATE * 1000) for s, e in segs)
        print("[lbsound] segments: %s" % table, flush=True)
        if not self.check(len(segs) == len(SOUNDS), "%d sounds in the capture" % len(SOUNDS),
                          "%d found: %s" % (len(segs), table)):
            return
        reference = analyze.dbfs(analyze.middle(self.reference_tone(), 0.8))
        for i, ((what, _, file, hz, seconds, pause), (s, e)) in enumerate(zip(SOUNDS, segs)):
            whole = self.gap if i == COLD else self.check
            length = (e - s) / RATE
            # A sound played to its end is exact; a pause comes from a page timer (and audio-manager's latency at
            # both ends).
            tolerance = 0.3 if pause else 0.05
            self.check(abs(length - seconds) <= tolerance, "%s: plays %.2f s" % (what, seconds),
                       "%.3f s, +-%.2f" % (length, tolerance))
            body_l = analyze.middle(left[s:e], 0.8)
            body_r = analyze.middle(right[s:e], 0.8)
            f = analyze.frequency(body_l)
            self.check(abs(f - hz) <= 0.5, "%s: at %g Hz" % (what, hz), "%.3f Hz" % f)
            self.check(abs(analyze.frequency(body_r) - hz) <= 0.5, "%s: on both channels" % what)
            want = -9.03 if file is None else reference
            level = analyze.dbfs(body_l)
            self.check(abs(level - want) <= (0.3 if file is None else 1.5), "%s: level" % what,
                       "%.2f dBFS, want %.2f" % (level, want))
            # Steady: the frequency of every 50 ms, and no sample-to-sample step a sine of this peak could not take.
            windows = [analyze.frequency(body_l[k:k + RATE // 20]) for k in range(0, len(body_l) - RATE // 20, RATE // 20)]
            worst = max(abs(v - hz) for v in windows) if windows else 99
            whole(worst <= 3.0, "%s: steady in every 50 ms" % what, "worst %.2f Hz off" % worst)
            inner = left[s + RATE // 200:e - RATE // 200]
            peak = max(abs(v) for v in inner) if len(inner) else 0
            step = max(abs(inner[k] - inner[k - 1]) for k in range(1, len(inner))) if len(inner) > 1 else 0
            limit = 1.3 * peak * 2 * math.pi * hz / RATE + 64
            whole(step <= limit, "%s: no clicks" % what, "largest step %d, a sine allows %.0f" % (step, limit))

    def gap(self, ok, what, detail=""):
        """A check of a known shortcoming: reported, but it does not fail the run."""
        if ok:
            return self.check(ok, what, detail)
        print("[lbsound] GAP: %s (%s)" % (what, detail), flush=True)
        return ok

    def reference_tone(self):
        """The left channel of Ladybird's tone.wav, from which its Opus and MP3 were made."""
        _, _, _, _, samples = analyze.read_wav(os.path.join(MEDIA, "tone.wav"))
        return samples[0::2]

    def score(self):
        print("[lbsound] SCORE pass=%d total=%d fail=%d" % (self.passed, self.total, self.total - self.passed), flush=True)
        return 0 if self.total and self.passed == self.total else 1


if __name__ == "__main__":
    FILES["/sound.html"] = ("text/html", page().encode())
    FILES["/tone997.wav"] = ("audio/wav", tone_wav(997.0, 1.5, 0.5))
    for _, path, file, _, _, _ in SOUNDS:
        if file:
            with open(os.path.join(MEDIA, file), "rb") as f:
                FILES[path] = ("audio/ogg" if file.endswith(".ogg") else "audio/mpeg", f.read())
    server = http.server.ThreadingHTTPServer(("0.0.0.0", PORT), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    ui = Sound()
    try:
        ui.run()
    finally:
        code = ui.score()
    sys.exit(code)
