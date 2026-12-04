#!/usr/bin/env python3
"""Checks the WAV that QEMU's wav audiodev captured during the audio suite.

    analyze.py CAPTURE.wav

The guest (tools/audio-suite/runner.c) plays, in this order, the signals of
/bin/audio-test (outside/iUserApps/net-tools/src/audio-test.c): tone, stereo,
sweep, counter, levels, then through the Audio syscall (the ring mapped into
the program, step 4): stream-counter, stream-volume 37, stream-mute and
stream-underrun (both muted, so they leave nothing), and then through
audio-manager (step 5, the WAVs of make_wavs.py played by /bin/play):
mgr-counter, mgr-tone44 (resampled from 44.1 kHz), the mix of mgr-left and
mgr-right (two programs at once), mgr-tone48 at stream volume 0.5 and again
at master volume 50 % (then muted: nothing more). Each is wrapped in 100 ms
of zeros, and QEMU writes nothing while no stream runs, so the capture is the
signals separated by silence. It is cut at every run of at least 50 ms where
both channels are within 2 LSB of zero, which must give exactly 16 segments
(stereo's 0.2 s gap and the 0.1 s gaps between the levels split those signals
too):

    tone | stereo-left | stereo-right | sweep | counter | levels 1..4 |
    stream-counter | stream-volume |
    mgr-counter | mgr-tone44 | mgr-mix | mgr-volume | mgr-master

QEMU's codec scales by its amp linearly (gain*255/74 of full scale, in
integer steps), so volume step 37 plays the tone at 127/255 of its level.

Each check prints "[audio-host] <name>: ok|FAIL (<detail>)"; the exit status
is 0 only when all of them pass. Pure standard library (no numpy, no audioop),
for Python 3.12 (WSL) and 3.14 (Windows) alike.
"""
import math
import struct
import sys
from array import array

RATE = 48000
SILENCE_LSB = 2            # |x| <= this on both channels counts as silence
SPLIT_FRAMES = RATE // 20  # 50 ms of silence separates segments
LENGTH_TOLERANCE = RATE * 5 // 1000   # +-5 ms
SEGMENT_NAMES = ["tone", "stereo-left", "stereo-right", "sweep", "counter",
                 "levels 1", "levels 2", "levels 3", "levels 4",
                 "stream-counter", "stream-volume",
                 "mgr-counter", "mgr-tone44", "mgr-mix", "mgr-volume", "mgr-master"]
EXPECTED_SEGMENTS = len(SEGMENT_NAMES)
FULL_SCALE = 32768.0


class Report:
    def __init__(self):
        self.passed = 0
        self.failed = 0

    def check(self, name, ok, detail):
        print(f"[audio-host] {name}: {'ok' if ok else 'FAIL'} ({detail})")
        if ok:
            self.passed += 1
        else:
            self.failed += 1
        return ok


def read_wav(path):
    """(channels, rate, bits, format tag, samples as array('h')) of a RIFF/WAVE file.

    QEMU writes the RIFF and data sizes only when it exits cleanly; after a
    kill they are 0, so a data size of 0 (or one past the end) means "to EOF".
    """
    with open(path, "rb") as f:
        data = f.read()
    if len(data) < 12 or data[0:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise ValueError("not a RIFF/WAVE file")
    fmt = None
    pcm = None
    pos = 12
    while pos + 8 <= len(data):
        chunk_id = data[pos:pos + 4]
        size = struct.unpack_from("<I", data, pos + 4)[0]
        body = pos + 8
        if chunk_id == b"data":
            end = len(data) if size == 0 or body + size > len(data) else body + size
            pcm = data[body:end]
            if fmt is not None:
                break
        elif chunk_id == b"fmt ":
            if size < 16 or body + 16 > len(data):
                raise ValueError("short fmt chunk")
            fmt = struct.unpack_from("<HHIIHH", data, body)
        pos = body + size + (size & 1)
        if size == 0 and chunk_id == b"data":
            break
    if fmt is None:
        raise ValueError("no fmt chunk")
    if pcm is None:
        raise ValueError("no data chunk")
    tag, channels, rate, _, _, bits = fmt
    frame_bytes = max(1, channels * bits // 8)
    pcm = pcm[:len(pcm) - len(pcm) % frame_bytes]
    samples = array("h")
    if bits == 16:
        samples.frombytes(pcm)
        if sys.byteorder == "big":
            samples.byteswap()
    return channels, rate, bits, tag, samples


def segments_of(left, right):
    """[start, end) frame ranges of sound separated by >= 50 ms of silence."""
    segs = []
    start = None
    last_sound = -1
    for i in range(len(left)):
        if -SILENCE_LSB <= left[i] <= SILENCE_LSB and -SILENCE_LSB <= right[i] <= SILENCE_LSB:
            continue
        if start is None:
            start = i
        elif i - last_sound - 1 >= SPLIT_FRAMES:
            segs.append((start, last_sound + 1))
            start = i
        last_sound = i
    if start is not None:
        segs.append((start, last_sound + 1))
    return segs


def crossings(x):
    """Interpolated positions (in frames) where x changes sign."""
    out = []
    prev = x[0]
    for i in range(1, len(x)):
        cur = x[i]
        if (prev < 0) != (cur < 0):
            out.append(i - 1 + prev / (prev - cur))
        prev = cur
    return out


def frequency(x):
    """Frequency from zero crossings, or 0.0 when there are too few."""
    c = crossings(x)
    if len(c) < 3 or c[-1] <= c[0]:
        return 0.0
    return (len(c) - 1) / 2.0 / ((c[-1] - c[0]) / RATE)


def dbfs(x):
    if len(x) == 0:
        return float("-inf")
    power = sum(v * v for v in x) / len(x)
    if power == 0:
        return float("-inf")
    return 10.0 * math.log10(power) - 20.0 * math.log10(FULL_SCALE)


def middle(x, fraction):
    """The middle `fraction` of x."""
    cut = int(len(x) * (1.0 - fraction) / 2.0)
    return x[cut:len(x) - cut]


def fmt_db(v):
    return "-inf" if v == float("-inf") else f"{v:.2f}"


def check_length(rep, name, seg, seconds):
    frames = seg[1] - seg[0]
    want = round(seconds * RATE)
    return rep.check(f"{name} length", abs(frames - want) <= LENGTH_TOLERANCE,
                     f"{frames / RATE * 1000:.2f} ms, want {seconds * 1000:.0f} +-5 ms")


def check_frequency(rep, name, x, want, tolerance):
    f = frequency(x)
    return rep.check(f"{name} frequency", abs(f - want) <= tolerance,
                     f"{f:.3f} Hz, want {want:g} +-{tolerance:g}")


def check_level(rep, name, x, want, tolerance=0.2):
    level = dbfs(x)
    return rep.check(name, level != float("-inf") and abs(level - want) <= tolerance,
                     f"{fmt_db(level)} dBFS, want {want:.2f} +-{tolerance:g}")


def check_tone(rep, left, right, seg):
    s, e = seg
    check_length(rep, "tone", seg, 1.0)
    cut = int(0.1 * RATE)
    mid_l = left[s + cut:e - cut]
    check_frequency(rep, "tone", mid_l, 997.0, 0.5)
    check_level(rep, "tone level left", mid_l, -9.03)
    check_level(rep, "tone level right", right[s + cut:e - cut], -9.03)
    first_diff = next((i - s for i in range(s, e) if left[i] != right[i]), None)
    rep.check("tone L==R", first_diff is None,
              "identical" if first_diff is None else
              f"differ first at frame {first_diff}: {left[s + first_diff]} vs {right[s + first_diff]}")
    # A pure sine satisfies x[n] = 2cos(w) x[n-1] - x[n-2]; rounding leaves at
    # most 2 LSB, so any lost, repeated or garbled sample stands out.
    c2 = 2.0 * math.cos(2.0 * math.pi * 997.0 / RATE)
    worst = 0.0
    worst_at = 0
    for x in (left, right):
        for n in range(s + 4, e - 2):
            r = abs(x[n] - c2 * x[n - 1] + x[n - 2])
            if r > worst:
                worst, worst_at = r, n - s
    rep.check("tone clicks", worst <= 8.0,
              f"largest predictor residual {worst:.1f} LSB at frame {worst_at}, limit 8")


def check_stereo(rep, left, right, seg_l, seg_r):
    check_length(rep, "stereo-left", seg_l, 0.5)
    s, e = seg_l
    check_frequency(rep, "stereo-left", middle(left[s:e], 0.8), 440.0, 1.0)
    level = dbfs(right[s:e])
    rep.check("stereo-left right channel silent", level <= -80.0, f"{fmt_db(level)} dBFS, want <= -80")
    check_length(rep, "stereo-right", seg_r, 0.5)
    s, e = seg_r
    check_frequency(rep, "stereo-right", middle(right[s:e], 0.8), 880.0, 1.0)
    level = dbfs(left[s:e])
    rep.check("stereo-right left channel silent", level <= -80.0, f"{fmt_db(level)} dBFS, want <= -80")


def check_sweep(rep, left, right, seg):
    s, e = seg
    check_length(rep, "sweep", seg, 2.0)
    longest = 0
    longest_at = 0
    run = 0
    for i in range(s, e):
        if -SILENCE_LSB <= left[i] <= SILENCE_LSB and -SILENCE_LSB <= right[i] <= SILENCE_LSB:
            run += 1
            if run > longest:
                longest, longest_at = run, i - run + 1 - s
        else:
            run = 0
    limit = RATE // 1000
    rep.check("sweep gaps", longest <= limit,
              f"longest zero run {longest} frames ({longest / RATE * 1000:.2f} ms) at frame {longest_at}, limit 1 ms")
    window = RATE // 50   # 20 ms
    f0 = frequency(left[s:s + window])
    rep.check("sweep start", abs(f0 - 100.0) <= 5.0, f"{f0:.1f} Hz over the first 20 ms, want 100 +-5%")
    f1 = frequency(left[e - window:e])
    rep.check("sweep end", abs(f1 - 10000.0) <= 500.0, f"{f1:.1f} Hz over the last 20 ms, want 10000 +-5%")


def check_counter(rep, left, right, seg, seconds=5, label="counter", gain=None):
    """The frame counter, bit-exact; with `gain` (a linear gain QEMU applied,
    below 1) each sample within 2 LSB of the scaled count instead, which still
    shows any lost or repeated packet (a USB packet is 48 frames)."""
    s, e = seg
    want_frames = seconds * RATE
    got_frames = e - s
    bad = None
    for n in range(max(got_frames, want_frames)):
        m = n + 4096
        want = (m & 0x7FFF, (m >> 15) & 0x7FFF)
        got = (left[s + n], right[s + n]) if n < got_frames else None
        if gain is not None and got is not None and n < want_frames:
            scaled = (math.floor(want[0] * gain), math.floor(want[1] * gain))
            if abs(got[0] - scaled[0]) <= 2 and abs(got[1] - scaled[1]) <= 2:
                continue
            bad = (n, got, scaled)
            break
        if n >= want_frames or got != want:
            bad = (n, got, want if n < want_frames else None)
            break
    if bad is None:
        rep.check(label, True, f"{want_frames} frames bit-exact" if gain is None else
                  f"{want_frames} frames, each within 2 LSB of the count x {gain:.4f}")
        return
    n, got, want = bad
    if got is None:
        detail = f"ends at frame {n}, want {want_frames} frames"
    elif want is None:
        detail = f"{got_frames} frames, want {want_frames}: extra frames from {n}"
    else:
        # Name what probably happened: the frame found belongs elsewhere in the count.
        found = (got[1] << 15 | got[0]) - 4096
        if 0 <= got[0] <= 0x7FFF and 0 <= got[1] <= 0x7FFF and 0 <= found < want_frames and found != n:
            what = f"frames lost ({found - n} skipped)" if found > n else f"frames repeated (back by {n - found})"
        else:
            what = "wrong sample"
        detail = (f"first bad frame {n}: got L={got[0]} R={got[1]}, want L={want[0]} R={want[1]}; "
                  f"{what}; segment {got_frames} frames, want {want_frames}")
    rep.check(label, False, detail)


def check_levels(rep, left, right, segs):
    for i, (seg, want) in enumerate(zip(segs, (-9.03, -15.05, -21.07, -27.09))):
        name = f"levels {i + 1}"
        check_length(rep, name, seg, 0.4)
        s, e = seg
        check_level(rep, f"{name} level left", middle(left[s:e], 0.8), want)
        check_level(rep, f"{name} level right", middle(right[s:e], 0.8), want)


def check_volume(rep, left, right, seg, usb=False):
    # 997 Hz at 0.5 (-9.03 dBFS) through QEMU's amp at step 37 of 74 (HDA),
    # or usb-audio's feature unit at step 37 of 256.
    want = -9.03 + (usb_gain_db(37) if usb else 20.0 * math.log10((37 * 255 // 74) / 255.0))
    check_length(rep, "stream-volume", seg, 1.0)
    s, e = seg
    check_frequency(rep, "stream-volume", middle(left[s:e], 0.8), 997.0, 0.5)
    check_level(rep, "stream-volume level left", middle(left[s:e], 0.8), want)
    check_level(rep, "stream-volume level right", middle(right[s:e], 0.8), want)


def qemu_gain_db(step):
    # QEMU's codec: amplitude step*255/74 (integer) of 255.
    return 20.0 * math.log10((step * 255 // 74) / 255.0)


# QEMU's usb-audio (hw/usb/dev-audio.c) takes a volume (1/256 dB, -32767 ..
# 2048 in steps of 136) as a linear gain vol/255, vol = (raw - 0x8000) * 255 /
# 0x8800 rounded, so its "0 dB" is 240/255 and only the top value is unity.
# The driver's step N sends -32767 + 136 N, the top step (255) its maximum.
USB_STEPS = 256
USB_ZERO_DB_STEP = 240   # audio-manager's master 100 %
USB_MASTER_50_STEP = 217 # master 50 %: -12 dB = 23 steps of 0.53 dB below 0 dB


def usb_volume_value(step):
    return 2048 if step >= USB_STEPS - 1 else -32767 + 136 * step


def usb_gain(step):
    raw = (usb_volume_value(step) - 0x8000) & 0xFFFF
    vol = min((raw * 255 + 0x4400) // 0x8800, 255)
    return vol / 255.0


def usb_gain_db(step):
    return 20.0 * math.log10(usb_gain(step))


def check_plain_tone(rep, left, right, seg, name, hz, want_db, seconds=1.0, tolerance=0.2):
    check_length(rep, name, seg, seconds)
    s, e = seg
    check_frequency(rep, name, middle(left[s:e], 0.8), hz, 0.5)
    check_level(rep, f"{name} level left", middle(left[s:e], 0.8), want_db, tolerance)
    check_level(rep, f"{name} level right", middle(right[s:e], 0.8), want_db, tolerance)


def check_mix(rep, left, right, seg, offset_db=0.0):
    # Two programs started a few ms apart: the segment is their union.
    s, e = seg
    frames = e - s
    rep.check("mgr-mix length", abs(frames - RATE) <= RATE * 50 // 1000,
              f"{frames / RATE * 1000:.2f} ms, want 1000 +-50 ms")
    check_frequency(rep, "mgr-mix left", middle(left[s:e], 0.8), 440.0, 1.0)
    check_frequency(rep, "mgr-mix right", middle(right[s:e], 0.8), 880.0, 1.0)
    check_level(rep, "mgr-mix level left", middle(left[s:e], 0.8), -9.03 + offset_db, 0.3)
    check_level(rep, "mgr-mix level right", middle(right[s:e], 0.8), -9.03 + offset_db, 0.3)


def main_hotplug(path):
    """The "usbplug" configuration: whatever QEMU kept from before the unplug
    (a new usb-audio may start the WAV again), then a 2 s counter played after
    the replug, which must be the last segment, bit-exact."""
    rep = Report()
    try:
        channels, rate, bits, tag, samples = read_wav(path)
    except (OSError, ValueError) as e:
        rep.check("format", False, f"{path}: {e}")
        return 1
    if not rep.check("format", tag == 1 and channels == 2 and rate == RATE and bits == 16,
                     f"tag {tag}, {channels} ch, {rate} Hz, {bits}-bit"):
        return 1
    left = samples[0::2]
    right = samples[1::2]
    segs = segments_of(left, right)
    table = ", ".join(f"{s / RATE:.3f}+{(e - s) / RATE * 1000:.1f}ms" for s, e in segs)
    if not rep.check("segments", len(segs) >= 1, f"{len(segs)} found: {table if table else 'all silent'}"):
        return 1
    check_counter(rep, left, right, segs[-1], 2, "counter after the replug")
    print(f"[audio-host] RESULT pass={rep.passed} fail={rep.failed}")
    return 0 if rep.failed == 0 else 1


def main_switch(hda_path, usb_path):
    """The "switch" configuration: a 1 s tone on the USB device (auto), one on
    the HDA (chosen), then the 3 s counter started on the HDA and moved to the
    USB device after about 1 s. Each capture: the tone first, a piece of the
    counter last."""
    rep = Report()
    for name, path, db in (("hda", hda_path, 0.0), ("usb", usb_path, usb_gain_db(USB_ZERO_DB_STEP))):
        try:
            channels, rate, bits, tag, samples = read_wav(path)
        except (OSError, ValueError) as e:
            rep.check(f"{name}: format", False, f"{path}: {e}")
            continue
        if not rep.check(f"{name}: format", tag == 1 and channels == 2 and rate == RATE and bits == 16,
                         f"tag {tag}, {channels} ch, {rate} Hz, {bits}-bit"):
            continue
        left = samples[0::2]
        right = samples[1::2]
        segs = segments_of(left, right)
        table = ", ".join(f"{s / RATE:.3f}+{(e - s) / RATE * 1000:.1f}ms" for s, e in segs)
        if not rep.check(f"{name}: segments", len(segs) >= 2, f"{len(segs)} found, want 2+: {table or 'all silent'}"):
            continue
        check_plain_tone(rep, left, right, segs[0], f"{name}: tone", 997.0, -9.03 + db, tolerance=0.3)
        s, e = segs[-1]
        rep.check(f"{name}: counter piece", (e - s) >= RATE // 4, f"{(e - s) / RATE * 1000:.0f} ms")
    print(f"[audio-host] RESULT pass={rep.passed} fail={rep.failed}")
    return 0 if rep.failed == 0 else 1


def main(argv):
    if len(argv) == 3 and argv[1] == "--usb-hotplug":
        return main_hotplug(argv[2])
    if len(argv) == 4 and argv[1] == "--switch":
        return main_switch(argv[2], argv[3])
    usb = len(argv) == 3 and argv[1] == "--usb"
    if usb:
        argv = [argv[0], argv[2]]
    if len(argv) != 2:
        print("usage: analyze.py [--usb|--usb-hotplug] CAPTURE.wav", file=sys.stderr)
        return 2
    rep = Report()
    try:
        channels, rate, bits, tag, samples = read_wav(argv[1])
    except (OSError, ValueError) as e:
        rep.check("format", False, f"{argv[1]}: {e}")
        return 1
    if not rep.check("format", tag == 1 and channels == 2 and rate == RATE and bits == 16,
                     f"tag {tag}, {channels} ch, {rate} Hz, {bits}-bit, {len(samples) // max(1, channels)} frames;"
                     f" want PCM (1), 2 ch, {RATE} Hz, 16-bit"):
        return 1
    left = samples[0::2]
    right = samples[1::2]
    segs = segments_of(left, right)
    table = ", ".join(f"{s / RATE:.3f}+{(e - s) / RATE * 1000:.1f}ms" for s, e in segs)
    if not rep.check("segments", len(segs) == EXPECTED_SEGMENTS,
                     f"{len(segs)} found, want {EXPECTED_SEGMENTS}: {table if table else 'all silent'}"):
        return 1
    check_tone(rep, left, right, segs[0])
    check_stereo(rep, left, right, segs[1], segs[2])
    check_sweep(rep, left, right, segs[3])
    check_counter(rep, left, right, segs[4])
    check_levels(rep, left, right, segs[5:9])
    check_counter(rep, left, right, segs[9], 3, "stream-counter")
    check_volume(rep, left, right, segs[10], usb)
    # --usb: audio-manager's master 100 % is the device's 0 dB step, which
    # QEMU's usb-audio plays at 240/255 (the plays above ran at the top step).
    mgr_gain = usb_gain(USB_ZERO_DB_STEP) if usb else None
    mgr_db = usb_gain_db(USB_ZERO_DB_STEP) if usb else 0.0
    check_counter(rep, left, right, segs[11], 3, "mgr-counter", mgr_gain)
    check_plain_tone(rep, left, right, segs[12], "mgr-tone44", 997.0, -9.03 + mgr_db, tolerance=0.3)
    check_mix(rep, left, right, segs[13], mgr_db)
    check_plain_tone(rep, left, right, segs[14], "mgr-volume", 997.0, -9.03 + mgr_db + 20.0 * math.log10(0.5))
    # Master 50 %: -12 dB, step 62 of QEMU's 74 (1 dB steps); USB: step 217.
    check_plain_tone(rep, left, right, segs[15], "mgr-master", 997.0,
                     -9.03 + (usb_gain_db(USB_MASTER_50_STEP) if usb else qemu_gain_db(62)))
    print(f"[audio-host] RESULT pass={rep.passed} fail={rep.failed}")
    return 0 if rep.failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
