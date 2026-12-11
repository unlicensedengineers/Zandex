#!/bin/sh
# The clip tools/mpv-port/check.py plays: 20 s of FFmpeg's moving test pattern
# (640x360, 30 fps) as VP9 with a 440 Hz tone as Opus, in WebM. Needs a host
# ffmpeg with libvpx and libopus. Out: build/mpv/clip.webm.
set -e
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
mkdir -p "$ROOT/build/mpv"
ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=30:duration=20 \
  -f lavfi -i sine=frequency=440:duration=20 -c:v libvpx-vp9 -b:v 600k -deadline realtime -cpu-used 8 \
  -c:a libopus -b:a 64k "$ROOT/build/mpv/clip.webm"
ls -la "$ROOT/build/mpv/clip.webm"
