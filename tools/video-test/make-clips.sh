#!/usr/bin/env bash
# The clips of the hardware decode check (tools/video-test/video-check): 4 s of
# FFmpeg's testsrc2 at 1280x720, 30 fps, as YouTube encodes them (H.264 High
# with B-frames; H.265 Main), in MP4. Needs a host ffmpeg with libx264/libx265
# (hippo: apt install ffmpeg). Out: build/video-test/{h264,h265}.mp4, which
# CMake bundles in /lib/video-test (rerun cmake).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
OUT="${VIDEO_TEST_OUT:-$ROOT/build/video-test}"
mkdir -p "$OUT"
src=(-f lavfi -i "testsrc2=size=1280x720:rate=30:duration=4" -pix_fmt yuv420p)
ffmpeg -hide_banner -loglevel error -y "${src[@]}" -c:v libx264 -profile:v high -preset medium -bf 3 -g 60 \
  -crf 23 -movflags +faststart "$OUT/h264.mp4"
ffmpeg -hide_banner -loglevel error -y "${src[@]}" -c:v libx265 -profile:v main -preset medium -x265-params \
  log-level=error:bframes=3:keyint=60 -crf 26 -tag:v hvc1 -movflags +faststart "$OUT/h265.mp4"
ls -la "$OUT"
