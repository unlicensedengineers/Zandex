# Audio suite

`tools/run-audio-suite.sh` checks HDA playback end to end. For each QEMU
configuration (`AUDIO_CONFIGS`, default `ich9 ich6 usb`) it boots the feature-suite
ISO with `/bin/login` replaced by `runner.c`. QEMU's `wav` audiodev records what
the guest plays, and `analyze.py` checks that recording on the host.

| Config | QEMU devices |
|---|---|
| `ich9` | `ich9-intel-hda,msi=on` + `hda-output` |
| `ich6` | `intel-hda,msi=on` + `hda-duplex` |
| `ich6-out` | `intel-hda,msi=on` + `hda-output` (not in the default list) |
| `usb` | `qemu-xhci` + `usb-audio,debug=2` (USB Audio Class 1, audio plan step 6) |
| `usbplug` | the same, pulled out mid-stream and plugged back in over QMP (not in the default list) |
| `switch` | `usb-audio` on `snd0` and `ich9-intel-hda` + `hda-output` on `snd1` (`<config>.hda.wav`): audio-manager's device switch (not in the default list) |

**USB (`usb`, `usbplug`):** the runner is built with `-DAUDIO_USB=1` and
`analyze.py` runs with `--usb`. QEMU's usb-audio applies its feature unit's
volume as a linear gain `vol/255`, where `vol` is the request's value mapped
from `-32767..2048` (1/256 dB) onto `0..255`. So its "0 dB" (the driver's
step 240 of 256) is 240/255, and only the top step is unity. The runner
therefore runs `audio-test volume max` first, which keeps the direct plays and
`stream-counter` bit-exact. `stream-volume 37` is expected at `vol` 37/255.
audio-manager's master 100 % is the 0 dB step (QEMU 239/255), so `--usb`
checks `mgr-counter` within 2 LSB of the scaled count. That still catches a
lost or repeated 48-frame packet. The mgr tones are expected 0.56 dB lower, and
master 50 % (step 217) at 216/255. The kernel-log checks look for the
`[usb-audio]` parse and stream lines instead of `[hda]`. usb-audio's
`debug=2` prints `usb-audio: output overrun` when its 32 ms buffer drops a
packet, and a failed run with that line is retried like `hda_audio_overrun`.

`usbplug` (`-DAUDIO_HOTPLUG=1`) boots the same devices plus QMP and runs only
the hot-plug check. `hotplug.py` deletes the device (`device_del uaudio`)
when the runner prints `[audio] HOTPLUG unplug`, while `audio-test
stream-counter 30` plays. It adds a new one when the runner prints
`[audio] HOTPLUG replug`. The guest checks the following:
- the device is gone (`[audio] device 0 ... is gone`);
- the play fails with ENODEV within 10 s;
- the same registry slot comes back (`is back`);
- a 2 s counter plays after the replug. `analyze.py --usb-hotplug` checks that
  this counter is the capture's last segment, bit-exact.

`switch` (`-DAUDIO_SWITCH=1`) runs only the device switch: `audioctl
devices` lists both with the USB one as auto, a 1 s tone plays there,
`audioctl device N` moves the output to the HDA for a second tone, and the
3 s counter starts there and is moved back by `audioctl device auto` after
1 s, without the play failing; `audioctl device 7` is refused. audio-manager's
log must show both devices opened, the close on the switch and no device
underruns. `analyze.py --switch HDA.wav USB.wav` checks each capture starts
with the tone (at the USB device's 0 dB gain for the USB one) and ends with a
piece of the counter.

Both use `-audiodev wav,id=snd0,path=OUT_DIR/<config>.wav,out.frequency=48000`.
At 48 kHz, unity gain and the integer mixing engine, the WAV holds the guest's
samples bit for bit.

**Guest** (`runner.c`, freestanding):
- Runs `/bin/audio-test info`, `tone`, `stereo`, `sweep`, `counter` and `levels`
  (`outside/iUserApps/net-tools/src/audio-test.c`, an mlibc program) and copies
  their output to the serial port.
- Checks for each play:
  - exit status 0;
  - every frame played;
  - interrupts > 0;
  - no underruns;
  - a duration of at least 90% of the signal.
- Checks the kernel log for these lines:
  - `[hda] interrupt: msi`
  - `[hda] output: pin`
  - `[audio] device ... registered`
- Prints `[audio] SCORE pass= total= fail= `, then restarts the machine.

**Exit:** the suite boots QEMU with `-no-reboot` and `-action shutdown=poweroff`.
The latter overrides the harness's `-no-shutdown`, which would otherwise pause
QEMU instead. So QEMU exits by itself, and its clean exit writes the WAV's
sizes. `run-os-testsuite.sh` reports `result=qemu-exited` and still requires
` fail=0 ` in the SCORE line.

**Host** (`analyze.py`, standard library only, Python 3.12/3.14):
- QEMU writes nothing while no stream runs. Each signal carries 100 ms of zeros
  on both sides, so the capture splits at silences of 50 ms or more (both
  channels within ±2 LSB). That must give 9 segments: tone, stereo left,
  stereo right, sweep, counter and four levels.
- tone: length, frequency 997 Hz, level −9.03 dBFS, L == R, and no clicks (a
  second-order predictor's residual stays within 8 LSB).
- stereo: 440 Hz on the left only, then 880 Hz on the right only.
- sweep: length, no gaps over 1 ms, 100 Hz at the start and 10 kHz at the end.
- counter: 240000 frames, bit-exact. It reports the first bad frame, and whether
  frames there were lost or repeated.
- levels: −9.03, −15.05, −21.07 and −27.09 dBFS.
- A WAV header whose data size is 0 (QEMU was killed) is read to the end of the
  file.

**Running it:**

```bash
tools/run-audio-suite.sh                  # WSL, TCG
QEMU_WIN=1 tools/run-audio-suite.sh       # Windows' QEMU with WHPX (the WAV path goes through winpath)
QEMU_ACCEL=kvm tools/run-audio-suite.sh   # hippo
python3 tools/audio-suite/analyze.py build/audio-suite/ich9.wav   # re-check a capture
```

Outputs go to `build/audio-suite` (`OUT_DIR`): the serial logs
`audio.<config>.serial.log`, the captures `<config>.wav` and the reports
`<config>.analyze.txt`. The run passes only if every configuration's SCORE line
has `fail=0` and every analysis passes.

**audio-manager (step 5):** after the direct plays, `make_wavs.py` makes five
WAVs (packed as `/lib/audio-suite/mgr-*.wav`) that `/bin/play` plays through
audio-manager at 70 ms latency (`audioctl latency 70`; QEMU's controller reads
about 21 ms ahead, in bursts). The capture must hold the counter bit for bit, a
44.1 kHz tone resampled to 997 Hz, the mix of two programs (left 440 Hz s16,
right 880 Hz float at 44.1 kHz), a tone at stream volume 0.5 and one at master
50 % (step 62 of QEMU's 74: linear 213/255). The guest also checks mute, that
a killed client's stream is dropped, and that the device is given back after
2 s idle.

**Flakiness under WHPX:** when the Windows host stalls, QEMU drops its codec's
8 KiB buffer (2048 frames missing in the capture, traced as
`hda_audio_overrun`). A failure in a run with that trace is run again, up to
three attempts. On a busy desktop that is not always enough; hippo's KVM is
the clean reference.
