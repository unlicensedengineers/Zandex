"""Screendumps for tools/run-chromium-check.sh: waits for each "CRCHECK_SHOT
NAME" line in the serial log and saves QEMU's screen as NAME.ppm through QMP
(TCP on 127.0.0.1:PORT), until CRCHECK_DONE or QEMU goes away."""
import json, os, socket, sys, time

log, port, out = sys.argv[1], int(sys.argv[2]), sys.argv[3]
done = set()
deadline = time.time() + 3600
while time.time() < deadline:
    try:
        text = open(log, "rb").read().decode("utf-8", "replace")
    except OSError:
        text = ""
    for line in text.splitlines():
        if line.startswith("CRCHECK_SHOT ") and line not in done:
            done.add(line)
            name = line.split()[1]
            try:
                s = socket.create_connection(("127.0.0.1", port), timeout=10)
                f = s.makefile("rw")
                f.readline()
                for cmd in ({"execute": "qmp_capabilities"},
                            {"execute": "screendump", "arguments": {"filename": os.path.join(out, name + ".ppm")}}):
                    f.write(json.dumps(cmd) + "\n"); f.flush()
                    while '"return"' not in (r := f.readline()) and '"error"' not in r:
                        pass
                s.close()
                print("screendump", name, flush=True)
            except OSError as e:
                print("screendump", name, "failed:", e, flush=True)
    if "CRCHECK_DONE" in text:
        break
    time.sleep(2)
