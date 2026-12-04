#!/usr/bin/env python3
"""The InstantOS Store's server (plans/store.md): standard library only.

  server.py --root DIR --cert server.pem --key server.key [--port 8443]

Serves what publish.py wrote under DIR (catalog, catalog.sig, pkg/, icons/)
and keeps the ratings:

  GET  /ratings        "ID TENTHS COUNT" per rated item
  GET  /ratings/ID     "summary TENTHS COUNT N1 N2 N3 N4 N5", then one line per
                       review, newest first: STARS \t DATE \t NAME \t VERSION \t TEXT
  POST /ratings/ID     who=<32 hex>&stars=1-5&name=..&version=..&text=..
                       (one rating per `who` and item; a second one replaces it)

Ratings live in DIR/ratings/ID.json. `who` is a random id the client made; it
is stored hashed and never sent back.
"""
import argparse
import hashlib
import json
import os
import re
import ssl
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ID = re.compile(r"^[a-z0-9][a-z0-9+._-]{0,63}$")
LOCK = threading.Lock()
ROOT = "."
MAX_TEXT = 600
LAST_POST = {}   # address -> time, a small brake on floods


def catalog_ids():
    ids = set()
    try:
        with open(os.path.join(ROOT, "catalog"), encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if line.startswith("[") and line.endswith("]"):
                    ids.add(line[1:-1])
    except OSError:
        pass
    return ids


def ratings_path(item):
    return os.path.join(ROOT, "ratings", item + ".json")


def load(item):
    try:
        with open(ratings_path(item), encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def summary(entries):
    counts = [0] * 5
    for e in entries.values():
        counts[e["stars"] - 1] += 1
    total = sum(counts)
    tenths = round(sum((i + 1) * c for i, c in enumerate(counts)) * 10 / total) if total else 0
    return tenths, total, counts


def clean(text, limit):
    return re.sub(r"[\x00-\x1f\x7f]+", " ", text).strip()[:limit]


class Handler(BaseHTTPRequestHandler):
    server_version = "InstantOSStore/1"
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        sys.stderr.write("%s %s %s\n" % (time.strftime("%Y-%m-%d %H:%M:%S"), self.address_string(), fmt % args))

    def send_text(self, code, text):
        body = text.encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "text/plain; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = urllib.parse.urlparse(self.path).path
        if path == "/ratings":
            lines = []
            directory = os.path.join(ROOT, "ratings")
            for name in sorted(os.listdir(directory)) if os.path.isdir(directory) else []:
                if name.endswith(".json"):
                    tenths, total, _ = summary(load(name[:-5]))
                    if total:
                        lines.append("%s %d %d" % (name[:-5], tenths, total))
            return self.send_text(200, "\n".join(lines) + ("\n" if lines else ""))
        match = re.match(r"^/ratings/([^/]+)$", path)
        if match:
            item = match.group(1)
            if not ID.match(item):
                return self.send_text(404, "no such item\n")
            entries = load(item)
            tenths, total, counts = summary(entries)
            lines = ["summary %d %d %s" % (tenths, total, " ".join(map(str, counts)))]
            for e in sorted(entries.values(), key=lambda e: -e["time"])[:50]:
                if e.get("text"):
                    lines.append("%d\t%s\t%s\t%s\t%s" % (e["stars"], time.strftime("%Y-%m-%d", time.gmtime(e["time"])),
                                                     e.get("name", ""), e.get("version", ""), e["text"]))
            return self.send_text(200, "\n".join(lines) + "\n")
        # Static files: only what publish.py makes.
        if not re.match(r"^/(catalog|catalog\.sig|pkg/[A-Za-z0-9+._-]+|icons/[A-Za-z0-9+._-]+)$", path):
            return self.send_text(404, "not found\n")
        full = os.path.join(ROOT, path.lstrip("/"))
        try:
            size = os.path.getsize(full)
            f = open(full, "rb")
        except OSError:
            return self.send_text(404, "not found\n")
        with f:
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(size))
            self.end_headers()
            while True:
                chunk = f.read(1 << 16)
                if not chunk:
                    break
                self.wfile.write(chunk)

    def do_POST(self):
        path = urllib.parse.urlparse(self.path).path
        match = re.match(r"^/ratings/([^/]+)$", path)
        length = int(self.headers.get("Content-Length") or 0)
        if not match or length <= 0 or length > 8192:
            return self.send_text(400, "bad request\n")
        item = match.group(1)
        form = urllib.parse.parse_qs(self.rfile.read(length).decode("utf-8", "replace"), keep_blank_values=True)
        who = form.get("who", [""])[0]
        stars = form.get("stars", [""])[0]
        if not ID.match(item) or item not in catalog_ids():
            return self.send_text(404, "no such item\n")
        if not re.match(r"^[0-9a-f]{32}$", who) or stars not in ("1", "2", "3", "4", "5"):
            return self.send_text(400, "bad rating\n")
        address = self.client_address[0]
        now = time.time()
        with LOCK:
            if now - LAST_POST.get(address, 0) < 2:
                return self.send_text(429, "slow down\n")
            LAST_POST[address] = now
            if len(LAST_POST) > 10000:
                LAST_POST.clear()
            entries = load(item)
            key = hashlib.sha256(who.encode()).hexdigest()[:32]
            entries[key] = {
                "stars": int(stars),
                "time": int(now),
                "name": clean(form.get("name", [""])[0], 40),
                "version": clean(form.get("version", [""])[0], 24),
                "text": clean(form.get("text", [""])[0], MAX_TEXT),
            }
            os.makedirs(os.path.join(ROOT, "ratings"), exist_ok=True)
            temporary = ratings_path(item) + ".new"
            with open(temporary, "w", encoding="utf-8") as f:
                json.dump(entries, f)
            os.replace(temporary, ratings_path(item))
        self.send_text(200, "ok\n")


def main():
    global ROOT
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", required=True)
    parser.add_argument("--cert", required=True)
    parser.add_argument("--key", required=True)
    parser.add_argument("--port", type=int, default=8443)
    parser.add_argument("--bind", default="0.0.0.0")
    parser.add_argument("--pidfile")
    args = parser.parse_args()
    ROOT = os.path.abspath(args.root)
    server = ThreadingHTTPServer((args.bind, args.port), Handler)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.minimum_version = ssl.TLSVersion.TLSv1_2
    context.load_cert_chain(args.cert, args.key)
    server.socket = context.wrap_socket(server.socket, server_side=True)
    if args.pidfile:
        with open(args.pidfile, "w") as f:
            f.write(str(os.getpid()))
    sys.stderr.write("store server on %s:%d, root %s\n" % (args.bind, args.port, ROOT))
    server.serve_forever()


if __name__ == "__main__":
    main()
