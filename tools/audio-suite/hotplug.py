#!/usr/bin/env python3
"""Pulls QEMU's usb-audio out and plugs it back in for the audio suite's
"usbplug" configuration (tools/run-audio-suite.sh), when the guest asks.

    hotplug.py --qmp unix:PATH|tcp:HOST:PORT --log SERIAL.log [--timeout SECONDS]

The guest (tools/audio-suite/runner.c built with -DAUDIO_HOTPLUG=1) prints
"[audio] HOTPLUG unplug" to the serial port: this deletes the device (QMP
device_del uaudio), which QEMU's xHCI reports as a disconnect on its port.
Then "[audio] HOTPLUG replug": a new usb-audio with the same id is added on the
same bus, which the guest enumerates as a fresh connect. Standard library only
(it runs on Windows' Python when QEMU does, QEMU_WIN=1).
"""
import argparse
import json
import os
import socket
import sys
import time


def log(text):
    print(f"[hotplug] {text}", flush=True)


class Qmp:
    def __init__(self, where, deadline):
        kind, _, rest = where.partition(":")
        while True:
            try:
                if kind == "unix":
                    self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                    self.sock.connect(rest)
                else:
                    host, _, port = rest.rpartition(":")
                    self.sock = socket.create_connection((host, int(port)), timeout=5)
                break
            except OSError:
                if time.time() > deadline:
                    raise
                time.sleep(0.5)
        self.sock.settimeout(30)
        self.buffer = b""
        self.read()   # the greeting
        self.command("qmp_capabilities")

    def read(self):
        while b"\n" not in self.buffer:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise OSError("QMP closed")
            self.buffer += chunk
        line, _, self.buffer = self.buffer.partition(b"\n")
        return json.loads(line)

    def command(self, name, **arguments):
        message = {"execute": name}
        if arguments:
            message["arguments"] = arguments
        self.sock.sendall(json.dumps(message).encode() + b"\n")
        while True:
            reply = self.read()
            if "event" in reply:
                log(f"event {reply['event']} {reply.get('data', {})}")
                continue
            return reply


def wait_for(path, text, deadline, start=0):
    """The offset just past `text` in the log, once it is there."""
    needle = text.encode()
    while time.time() < deadline:
        try:
            with open(path, "rb") as f:
                data = f.read()
            at = data.find(needle, start)
            if at >= 0:
                return at + len(needle)
        except OSError:
            pass
        time.sleep(0.2)
    return -1


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--qmp", required=True)
    parser.add_argument("--log", required=True)
    parser.add_argument("--timeout", type=float, default=600)
    args = parser.parse_args()
    deadline = time.time() + args.timeout

    at = wait_for(args.log, "[audio] HOTPLUG unplug", deadline)
    if at < 0:
        log("the guest never asked for the unplug")
        return 1
    qmp = Qmp(args.qmp, deadline)
    reply = qmp.command("device_del", id="uaudio")
    log(f"device_del uaudio: {reply}")
    if "error" in reply:
        return 1

    at = wait_for(args.log, "[audio] HOTPLUG replug", deadline, at)
    if at < 0:
        log("the guest never asked for the replug")
        return 1
    # The id is free once QEMU has finished deleting the old device.
    for _ in range(50):
        reply = qmp.command("device_add", driver="usb-audio", id="uaudio", bus="xhci.0", audiodev="snd0", debug=2)
        if "error" not in reply:
            break
        time.sleep(0.2)
    log(f"device_add usb-audio: {reply}")
    return 0 if "error" not in reply else 1


if __name__ == "__main__":
    sys.exit(main())
