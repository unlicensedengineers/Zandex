#!/usr/bin/env python3
"""What the web sees of Chromium on Zandex, over DevTools (QEMU, WHPX, this
PC's connection). Boots the image, waits for chrome (autorun.sh), reads the
browser's own properties (clock against the host's, time zone, WebGL), then
plays a YouTube watch page for a while and reports the player's answer.

  python probe.py --iso ISO --disk DISK --out DIR [--port N] [--video ID] [--seconds N] VARIANT ...

Each VARIANT (default: skew=0) is one watch page in a fresh browser context:
skew=S (the clock S seconds off the host's), gpukill=N (the GPU process killed
N times as the page loads), zone=NAME (DevTools' time zone override).
"""
import argparse
import base64
import http.server
import json
import os
import socket
import struct
import subprocess
import sys
import threading
import time
import urllib.parse
import urllib.request
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "netsurf-suite"))
from drive import Qmp  # noqa: E402

FACTS = """(async () => {
  const gl = document.createElement('canvas').getContext('webgl');
  const dbg = gl && gl.getExtension('WEBGL_debug_renderer_info');
  return JSON.stringify({ ua: navigator.userAgent, platform: navigator.platform, webdriver: navigator.webdriver,
    langs: navigator.languages, zone: Intl.DateTimeFormat().resolvedOptions().timeZone,
    offset: new Date().getTimezoneOffset(), now: Date.now(), perf: performance.timeOrigin + performance.now(),
    cores: navigator.hardwareConcurrency, memory: navigator.deviceMemory, plugins: navigator.plugins.length,
    webgl: gl ? (dbg ? gl.getParameter(dbg.UNMASKED_RENDERER_WEBGL) : 'yes') : null,
    webgl2: !!document.createElement('canvas').getContext('webgl2'), screen: [screen.width, screen.height, screen.colorDepth],
    voices: speechSynthesis.getVoices().length, touch: navigator.maxTouchPoints, chrome: typeof chrome }); })()"""
PLAYER = """(() => { const p = document.getElementById('movie_player'); const v = document.querySelector('video');
  let r = null; try { r = p.getPlayerResponse().playabilityStatus; } catch (e) {}
  let s = null; try { s = p.getVideoStats && p.getPlayerState(); } catch (e) {}
  const err = document.querySelector('.ytp-error-content-wrap, yt-playability-error-supported-renderers');
  return JSON.stringify({ title: document.title, status: r && r.status, reason: r && r.reason, state: s,
    t: v && v.currentTime, ahead: v && v.buffered.length ? v.buffered.end(v.buffered.length - 1) - v.currentTime : null,
    error: err && err.innerText.slice(0, 300) }); })()"""


KILL = """k=0
for try in $(seq 1 60); do
  for p in /proc/[0-9]*; do
    case "$(tr '\\0' ' ' < $p/cmdline 2>/dev/null)" in
      *--type=gpu-process*) kill -ABRT ${p#/proc/} && k=$((k+1)) && echo killed ${p#/proc/}; sleep 1; break;;
    esac
  done
  [ $k -ge %d ] && break
  sleep 0.3
done"""


class Guest(http.server.BaseHTTPRequestHandler):
    """Commands for autorun.sh's loop."""
    command, answer, n = b"", None, 0

    def do_GET(self):
        self.send_response(200); self.send_header("Content-Length", str(len(Guest.command))); self.end_headers()
        self.wfile.write(Guest.command)

    def do_POST(self):
        Guest.answer = self.rfile.read(int(self.headers["Content-Length"])).decode("utf-8", "replace")
        self.send_response(200); self.send_header("Content-Length", "0"); self.end_headers()

    def log_message(self, *args):
        pass

    @staticmethod
    def run(script, wait=30):
        Guest.answer = None
        Guest.n += 1
        Guest.command = ("# %d\n%s\n" % (Guest.n, script)).encode()
        end = time.time() + wait
        while Guest.answer is None and time.time() < end:
            time.sleep(0.2)
        return Guest.answer


def tabs(port):
    return json.load(urllib.request.urlopen("http://127.0.0.1:%d/json" % port, timeout=20))


class Page:
    def __init__(self, port, path=None):
        if path is None:
            path = [t for t in tabs(port) if t["type"] == "page"][0]["webSocketDebuggerUrl"].split("/", 3)[3]
        self.s = socket.create_connection(("127.0.0.1", port), 60)
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall(("GET /%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                        "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n" % (path, port, key)).encode())
        self.f = self.s.makefile("rb")
        while self.f.readline().strip():
            pass
        self.n = 0
        self.events = []

    def call(self, method, **params):
        self.n += 1
        data = json.dumps({"id": self.n, "method": method, "params": params}).encode()
        head = bytes([0x81]) + (bytes([0x80 | len(data)]) if len(data) < 126 else bytes([0xFE]) + struct.pack(">H", len(data)))
        self.s.sendall(head + b"\0\0\0\0" + data)
        while True:
            body = b""
            while True:
                a, b = self.f.read(2)
                size = b & 127
                size = struct.unpack(">H", self.f.read(2))[0] if size == 126 else \
                    struct.unpack(">Q", self.f.read(8))[0] if size == 127 else size
                body += self.f.read(size)
                if a & 0x80:
                    break
            msg = json.loads(body)
            if "method" in msg:
                self.events.append((time.time(), msg["method"], msg["params"]))
            if msg.get("id") == self.n:
                return msg.get("result", msg)

    def eval(self, js):
        r = self.call("Runtime.evaluate", expression=js, awaitPromise=True, returnByValue=True)
        return json.loads(r["result"]["value"]) if "value" in r.get("result", {}) else r


def trace(events, begun):
    """YouTube's attestation, as requests: what was asked, when, how it ended
    (never the tokens), and what its player reported about itself."""
    asked, lines, video = {}, [], {}
    wanted = ("/att/", "GenerateIT", "/api/jnn/", "/js/bg/", "/js/th/", "botguard", "waa-pa", "/v1/player")
    for t, method, p in events:
        rid = p.get("requestId")
        if method == "Network.requestWillBeSent":
            url = p["request"]["url"]
            asked[rid] = (t, url)
            q = urllib.parse.parse_qs(urllib.parse.urlsplit(url).query)
            body = urllib.parse.parse_qs(p["request"].get("postData", ""))
            error = q.get("error") or body.get("error")
            if "/api/stats/qoe" in url and error:
                lines.append("%5.1f s player reports error %s" % (t - begun, error[0][:200]))
        elif method in ("Network.responseReceived", "Network.loadingFailed") and rid in asked:
            t0, url = asked[rid]
            if "googlevideo.com" in url:
                how = str(p["response"]["status"] if "response" in p else p.get("errorText"))
                video[how] = video.get(how, 0) + 1
            if any(w in url for w in wanted):
                how = p["response"]["status"] if "response" in p else p.get("errorText")
                lines.append("%5.1f s %s: %s after %.1f s" % (t0 - begun, url.split("?")[0][-70:], how, t - t0))
    return lines + ["video requests: %d asked, answers %s" % (
        sum("googlevideo.com" in u for _, u in asked.values()), video)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--iso"); ap.add_argument("--disk"); ap.add_argument("--out", required=True)
    ap.add_argument("--host-browser", help="this browser of the computer running this (Windows, or Linux under xvfb-run) in a fresh profile instead of the VM: the control")
    ap.add_argument("--port", type=int, default=45700); ap.add_argument("--video", default="aqz-KE-bpKQ")
    ap.add_argument("--seconds", type=int, default=65)
    ap.add_argument("--facts", action="store_true", help="only facts.js, all a page can tell, into OUT/facts.json")
    ap.add_argument("--memory", default="4G", help="the VM's")
    ap.add_argument("variants", nargs="*", default=["skew=0"])
    a = ap.parse_args()
    q = r"C:\Program Files\qemu"
    os.makedirs(a.out, exist_ok=True)
    out = os.path.abspath(a.out)
    vars_fd, serial = os.path.join(out, "vars.fd"), os.path.join(out, "serial.log")
    if not a.host_browser:
        open(vars_fd, "wb").write(open(q + r"\share\edk2-i386-vars.fd", "rb").read())
    open(serial, "wb").close()
    if a.host_browser:
        vm = subprocess.Popen([a.host_browser, "--remote-debugging-port=%d" % a.port, "--remote-allow-origins=*",
                               "--user-data-dir=" + os.path.join(out, "profile"), "--no-first-run", "--mute-audio",
                               "--no-default-browser-check", "--autoplay-policy=no-user-gesture-required",
                               "--window-size=1280,720", "about:blank"])
    else:
        vm = subprocess.Popen([q + r"\qemu-system-x86_64.exe",
        "-drive", r"if=pflash,format=raw,readonly=on,file=%s\share\edk2-x86_64-code.fd" % q,
        "-drive", "if=pflash,format=raw,file=" + vars_fd, "-drive", "file=%s,media=cdrom" % os.path.abspath(a.iso),
        "-device", "ich9-ahci,id=ahci", "-drive", "id=d,file=%s,if=none,format=raw,snapshot=on" % os.path.abspath(a.disk),
        "-device", "ide-hd,drive=d,bus=ahci.0", "-device", "qemu-xhci", "-device", "usb-kbd", "-device", "usb-mouse",
        "-audiodev", "none,id=snd0", "-device", "ich9-intel-hda", "-device", "hda-output,audiodev=snd0",
        "-netdev", "user,id=n,hostfwd=tcp:127.0.0.1:%d-:9223" % a.port, "-device", "virtio-net-pci,disable-legacy=on,netdev=n",
        "-fw_cfg", "name=opt/instantos/autologin,string=root", "-qmp", "tcp:127.0.0.1:%d,server=on,wait=off" % (a.port + 1),
        "-m", a.memory, "-smp", "4", "-display", "none", "-monitor", "none", "-serial", "file:" + serial, "-no-reboot",
        "-accel", "whpx,kernel-irqchip=off"])
    httpd = http.server.ThreadingHTTPServer(("127.0.0.1", a.port + 2), Guest)
    threading.Thread(target=httpd.serve_forever, daemon=True).start()
    t0 = time.time()
    say = lambda *v: print("[%4ds]" % (time.time() - t0), *v, flush=True)
    try:
        qmp = None if a.host_browser else Qmp("tcp:127.0.0.1:%d" % (a.port + 1))
        page = None
        while time.time() - t0 < 420 and page is None:
            time.sleep(3)
            try:
                page = Page(a.port)
            except (OSError, ValueError, IndexError):
                pass
        if page is None:
            say("chrome did not answer"); return 1
        say("chrome answers")
        if a.facts:
            page.call("Page.navigate", url="https://example.com/"); time.sleep(6)
            here = os.path.dirname(os.path.abspath(__file__))
            facts = page.eval(open(os.path.join(here, "facts.js"), encoding="utf-8").read())
            json.dump(facts, open(os.path.join(out, "facts.json"), "w", encoding="utf-8"), indent=1)
            say("%d facts in %s" % (len(facts), os.path.join(out, "facts.json")))
            return 0
        page.call("Page.navigate", url="https://www.youtube.com/robots.txt"); time.sleep(8)
        host0 = time.time(); facts = page.eval(FACTS)
        say(json.dumps(facts, indent=1))
        if isinstance(facts, dict) and "now" in facts:
            say("Date.now() minus the host's clock: %.3f s" % (facts["now"] / 1000 - host0))
        path = json.load(urllib.request.urlopen("http://127.0.0.1:%d/json/version" % a.port, timeout=20))
        browser = Page(a.port, path["webSocketDebuggerUrl"].split("/", 3)[3])
        clock = lambda: page.eval("JSON.stringify(Date.now())") / 1000 - time.time()
        for i, variant in enumerate(a.variants):
            name, _, value = variant.partition("=")
            want = float(value) if name == "skew" else 0.0
            if not a.host_browser:
                Guest.run("/probe/skew %.3f" % (want - clock()))
            off = clock()
            context = browser.call("Target.createBrowserContext")["browserContextId"]
            target = browser.call("Target.createTarget", url="about:blank", browserContextId=context)["targetId"]
            tab = Page(a.port, "devtools/page/" + target)
            if name == "zone":
                tab.call("Emulation.setTimezoneOverride", timezoneId=value)
            browser.call("Target.activateTarget", targetId=target)
            tab.call("Network.enable")
            begun = time.time()
            tab.call("Page.navigate", url="https://www.youtube.com/watch?v=" + a.video)
            if name == "gpukill":
                say(Guest.run(KILL % int(value), 60))
            end, last, failed = time.time() + a.seconds, None, None
            while time.time() < end and not failed:
                time.sleep(3)
                now = tab.eval(PLAYER)
                if now.get("error") and now["error"].strip():
                    failed = now["error"].strip().replace("\n", " ")
                elif now.get("status") not in (None, "OK"):
                    failed = "%s: %s" % (now["status"], now["reason"])
                else:
                    last = now
            say("%-14s clock %+.2f s: %s, played to %.0f s" % (variant, off,
                "FAILED (%s)" % failed if failed else "plays" if ((last or {}).get("t") or 0) > a.seconds / 2
                else "NO RESULT, it hardly played (%s)" % json.dumps(last), (last or {}).get("t") or 0))
            shot = tab.call("Page.captureScreenshot", format="png").get("data")
            if shot:
                open(os.path.join(out, "%02d-page.png" % i), "wb").write(base64.b64decode(shot))
            for line in trace(tab.events, begun):
                say("    " + line)
            if qmp:
                qmp.screendump(os.path.join(out, "%02d-%s.ppm" % (i, variant.replace("=", "").replace("/", "-"))))
            tab.s.close()
            browser.call("Target.closeTarget", targetId=target)
            browser.call("Target.disposeBrowserContext", browserContextId=context)
        log = open(serial, "rb").read().decode("latin-1")
        say("GPU process deaths:", log.count("GPU process exited unexpectedly"))
    finally:
        vm.kill()
    return 0


if __name__ == "__main__":
    sys.exit(main())
