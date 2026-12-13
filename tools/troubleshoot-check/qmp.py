#!/usr/bin/env python3
"""A few QMP actions for tools/run-troubleshoot-check.sh (Windows' Python:
WSL cannot reach Windows' 127.0.0.1).

    qmp.py PORT shot FILE.ppm
    qmp.py PORT keys KEY [KEY ...]        each pressed and let go, 150 ms apart
    qmp.py PORT spam KEY SECONDS          KEY every 100 ms for SECONDS
    qmp.py PORT wait                      until QMP answers (up to 60 s)
"""
import json
import socket
import sys
import time


def connect(port, patience=60):
    end = time.time() + patience
    while True:
        try:
            s = socket.create_connection(("127.0.0.1", port), timeout=5)
            f = s.makefile("rw")
            json.loads(f.readline())
            f.write(json.dumps({"execute": "qmp_capabilities"}) + "\n")
            f.flush()
            f.readline()
            return s, f
        except OSError:
            if time.time() > end:
                raise
            time.sleep(0.05)


def run(f, cmd, args=None):
    f.write(json.dumps({"execute": cmd, "arguments": args or {}}) + "\n")
    f.flush()
    while True:
        r = json.loads(f.readline())
        if "return" in r or "error" in r:
            return r


def key(f, name):
    run(f, "send-key", {"keys": [{"type": "qcode", "data": name}], "hold-time": 60})


def main():
    port, action = int(sys.argv[1]), sys.argv[2]
    s, f = connect(port)
    if action == "shot":
        print(run(f, "screendump", {"filename": sys.argv[3]}))
    elif action == "keys":
        for k in sys.argv[3:]:
            key(f, k)
            time.sleep(0.15)
    elif action == "spam":
        end = time.time() + float(sys.argv[4])
        while time.time() < end:
            key(f, sys.argv[3])
            time.sleep(0.1)
    s.close()


if __name__ == "__main__":
    main()
