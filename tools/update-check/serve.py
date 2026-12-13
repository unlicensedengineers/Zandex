#!/usr/bin/env python3
"""Serves DIR over plain HTTP on 127.0.0.1:PORT for tools/run-update-check.sh,
logging each request to stderr and writing its pid to PIDFILE."""
import functools
import http.server
import os
import sys

directory, port, pidfile = sys.argv[1], int(sys.argv[2]), sys.argv[3]
with open(pidfile, "w") as f:
    f.write(str(os.getpid()))
handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=directory)
http.server.ThreadingHTTPServer(("127.0.0.1", port), handler).serve_forever()
