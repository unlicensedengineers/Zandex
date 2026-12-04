#!/usr/bin/env bash
# Audio playback (HDA): boots a test ISO whose /bin/login (tools/audio-suite/runner.c)
# plays the signals of /bin/audio-test while QEMU records the output into a WAV,
# then checks the WAV on the host (tools/audio-suite/analyze.py). One boot per
# QEMU configuration; passes only when every boot reports
# "[audio] SCORE ... fail=0" and every WAV passes the analysis.
#
#   AUDIO_CONFIGS="ich9 ich6 usb"  the configurations (default these three):
#       ich9  ich9-intel-hda + hda-output   ich6  intel-hda + hda-duplex (both MSI)
#       usb   qemu-xhci + usb-audio (USB Audio Class 1, step 6): the runner is
#             built with -DAUDIO_USB=1 and analyze.py runs with --usb
#   QEMU_WIN=1       Windows' QEMU with WHPX     QEMU_ACCEL=kvm  on Linux with KVM (hippo)
#   QEMU_SMP=N       CPUs (default 2)            SKIP_BUILD=1 / SKIP_CMAKE=1  as run-os-testsuite.sh
#                    (an ISO whose runner is another flavor, OUT_DIR/runner.flavor, is repacked anyway)
#   OUT_DIR=DIR      ISO, serial logs, WAVs and analyses (default build/audio-suite)
#
# The runner restarts the machine when done; with -no-reboot and
# "-action shutdown=poweroff" QEMU then exits by itself, which is what writes the
# WAV's header (a kill would leave its sizes 0; analyze.py copes, but under
# Windows stdio's last buffer would be lost too).
#
# Prerequisites: tools/build-mlibc.sh (audio-test is an mlibc program); hda.idrv
# comes from the cmake build like every driver module.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
export OUT_DIR="${OUT_DIR:-$BUILD_DIR/audio-suite}"
MLIBC_ROOT="$BUILD_DIR/mlibc-root"
[ -f "$MLIBC_ROOT/lib/libc.so" ] || { echo "mlibc is not built (tools/build-mlibc.sh)" >&2; exit 2; }
mkdir -p "$OUT_DIR"
OUT_DIR="$(cd "$OUT_DIR" && pwd)"   # absolute: QEMU (and winpath) get it
case "$OUT_DIR" in
  *[\ ,]*) echo "audio-suite: OUT_DIR must not contain spaces or commas (QEMU's -audiodev path): $OUT_DIR" >&2; exit 2 ;;
esac

# /bin/audio-test, built as CMake builds the other mlibc tools.
CFLAGS="--target=x86_64-unknown-elf -ffreestanding -fPIE -fno-stack-protector -O2 -nostdlibinc -isystem $MLIBC_ROOT/include -D_GNU_SOURCE -Wall"
LDFLAGS="--target=x86_64-unknown-elf -pie -nostdlib -fuse-ld=lld -L$MLIBC_ROOT/lib -Wl,--dynamic-linker,/lib/mlibc/ld-instantos.so -Wl,-rpath,/lib/mlibc $MLIBC_ROOT/lib/crt1.o"
clang $CFLAGS -c "$ROOT/outside/iUserApps/net-tools/src/audio-test.c" -o "$OUT_DIR/audio-test.o"
clang $LDFLAGS -o "$OUT_DIR/audio-test" "$OUT_DIR/audio-test.o" -lc
EXTRA="bin/audio-test:$OUT_DIR/audio-test"
# The WAVs audio-manager plays (step 5).
python3 "$ROOT/tools/audio-suite/make_wavs.py" "$OUT_DIR/wavs"
for wav_file in mgr-counter mgr-tone44 mgr-left mgr-right mgr-tone48; do
  EXTRA="$EXTRA lib/audio-suite/$wav_file.wav:$OUT_DIR/wavs/$wav_file.wav"
done
for lib in ld-instantos.so libc.so libm.so libdl.so libpthread.so librt.so; do
  [ -f "$MLIBC_ROOT/lib/$lib" ] && EXTRA="$EXTRA lib/mlibc/$lib:$MLIBC_ROOT/lib/$lib"
done

if [ "${QEMU_WIN:-0}" = 1 ]; then
  . "$ROOT/tools/lib/qemu-win.sh"   # winpath: Windows' QEMU writes the WAV
fi

status=0
summary=()
skip_build="${SKIP_BUILD:-0}"
skip_cmake="${SKIP_CMAKE:-0}"
# Which runner the ISO in OUT_DIR has (hda, usb, usbplug): recorded at each build.
built_flavor="$(cat "$OUT_DIR/runner.flavor" 2>/dev/null || echo hda)"
for cfg in ${AUDIO_CONFIGS:-ich9 ich6 usb}; do
  flavor=hda; analyze_args=(); overrun_trace="hda_audio_overrun"
  case "$cfg" in
    ich9) devices="-device ich9-intel-hda,msi=on -device hda-output,audiodev=snd0" ;;
    ich6) devices="-device intel-hda,msi=on -device hda-duplex,audiodev=snd0" ;;
    ich6-out) devices="-device intel-hda,msi=on -device hda-output,audiodev=snd0" ;;
    # usb-audio's debug=2 reports each packet it drops when its 32 ms buffer
    # is full ("output overrun"): the analog of hda_audio_overrun.
    usb) devices="-device qemu-xhci,id=xhci -device usb-audio,id=uaudio,bus=xhci.0,audiodev=snd0,debug=2"
         flavor=usb; analyze_args=(--usb); overrun_trace="usb-audio: output overrun" ;;
    # The same, pulled out while a stream plays and plugged back in over QMP
    # (tools/audio-suite/hotplug.py, when the runner asks on the serial port).
    usbplug) devices="-device qemu-xhci,id=xhci -device usb-audio,id=uaudio,bus=xhci.0,audiodev=snd0,debug=2"
         flavor=usbplug; analyze_args=(--usb-hotplug); overrun_trace="usb-audio: output overrun" ;;
    # Both at once (usb-audio on snd0, the HDA on snd1, captured to
    # $cfg.hda.wav): audio-manager's output moved between them (audioctl device).
    switch) devices="-device qemu-xhci,id=xhci -device usb-audio,id=uaudio,bus=xhci.0,audiodev=snd0,debug=2 -device ich9-intel-hda,msi=on -device hda-output,audiodev=snd1"
         flavor=switch; analyze_args=(--switch "$OUT_DIR/$cfg.hda.wav"); overrun_trace="hda_audio_overrun\|usb-audio: output overrun" ;;
    *) echo "audio-suite: unknown configuration $cfg (ich9, ich6, ich6-out, usb, usbplug, switch)" >&2; exit 2 ;;
  esac
  # One ISO serves every configuration of a flavor; for another flavor the
  # runner is compiled again and repacked (the kernel and the rest stay).
  if [ "$flavor" != "$built_flavor" ]; then
    skip_build=0
  fi
  case "$flavor" in
    usb) runner_flags="-DAUDIO_USB=1" ;;
    usbplug) runner_flags="-DAUDIO_USB=1 -DAUDIO_HOTPLUG=1" ;;
    switch) runner_flags="-DAUDIO_SWITCH=1" ;;
    *) runner_flags="" ;;
  esac
  wav="$OUT_DIR/$cfg.wav"
  log="$OUT_DIR/audio.$cfg.serial.log"
  rm -f "$wav" "$OUT_DIR/$cfg.analyze.txt"
  if [ "${QEMU_WIN:-0}" = 1 ]; then wav_arg="$(winpath "$wav")"; else wav_arg="$wav"; fi
  # -no-shutdown (run-os-testsuite.sh) would turn the guest's restart, which
  # -no-reboot makes a shutdown, into a pause; the later -action wins. The
  # trace reports QEMU dropping its codec's 8 KiB buffer when the host stalls
  # (a loaded Windows host does): a capture gap that is not the guest's. The
  # audio backend's timer runs every 2 ms (QEMU's default 10 ms let the
  # codec's buffer overflow several times a run under WHPX).
  audio_args="$devices -audiodev wav,id=snd0,path=$wav_arg,out.frequency=48000,timer-period=${AUDIO_TIMER_US:-2000} -action shutdown=poweroff"
  if [ "$flavor" = switch ]; then
    if [ "${QEMU_WIN:-0}" = 1 ]; then wav2_arg="$(winpath "$OUT_DIR/$cfg.hda.wav")"; else wav2_arg="$OUT_DIR/$cfg.hda.wav"; fi
    audio_args="$audio_args -audiodev wav,id=snd1,path=$wav2_arg,out.frequency=48000,timer-period=${AUDIO_TIMER_US:-2000}"
  fi
  case "$flavor" in hda|switch) audio_args="$audio_args -trace hda_audio_overrun" ;; esac
  for attempt in 1 2 3; do
    if [ "$attempt" = 1 ]; then
      echo "== audio-suite: $cfg =="
    else
      echo "== audio-suite: $cfg again, attempt $attempt (QEMU dropped audio on a host stall) =="
    fi
    rm -f "$wav" "$OUT_DIR/$cfg.hda.wav"
    guest=ok
    harness_out="$OUT_DIR/$cfg.harness.txt"
    run_args="$audio_args"
    plug_pid=""
    if [ "$flavor" = usbplug ]; then
      # QMP for hotplug.py: TCP on Windows' localhost when QEMU runs there (its
      # helper then runs on Windows' Python), else a Unix socket outside drvfs.
      rm -f "$log" "$OUT_DIR/$cfg.hotplug.txt"
      if [ "${QEMU_WIN:-0}" = 1 ]; then
        qmp_port="${AUDIO_QMP_PORT:-4471}"
        run_args="$run_args -qmp tcp:127.0.0.1:$qmp_port,server=on,wait=off"
        python.exe "$(winpath "$ROOT/tools/audio-suite/hotplug.py")" --qmp "tcp:127.0.0.1:$qmp_port" \
          --log "$(winpath "$log")" --timeout "${QEMU_TIMEOUT:-600}" > "$OUT_DIR/$cfg.hotplug.txt" 2>&1 &
      else
        qmp_dir="$(mktemp -d)"
        run_args="$run_args -qmp unix:$qmp_dir/qmp.sock,server=on,wait=off"
        python3 "$ROOT/tools/audio-suite/hotplug.py" --qmp "unix:$qmp_dir/qmp.sock" \
          --log "$log" --timeout "${QEMU_TIMEOUT:-600}" > "$OUT_DIR/$cfg.hotplug.txt" 2>&1 &
      fi
      plug_pid=$!
    fi
    SUITE_TAG=audio RUNNER_SRC="$ROOT/tools/audio-suite/runner.c" EXTRA_INITRD="$EXTRA" LOG="$log" \
    RUNNER_EXTRA_CFLAGS="$runner_flags" SKIP_BUILD="$skip_build" SKIP_CMAKE="$skip_cmake" QEMU_EXTRA_ARGS="$run_args ${QEMU_EXTRA_ARGS:-}" \
    QEMU_SMP="${QEMU_SMP:-2}" QEMU_TIMEOUT="${QEMU_TIMEOUT:-600}" \
      "$ROOT/tools/run-os-testsuite.sh" 2>&1 | tee "$harness_out" || guest=FAIL
    [ "${PIPESTATUS[0]}" = 0 ] || guest=FAIL
    if [ -n "$plug_pid" ]; then
      for _ in $(seq 1 50); do kill -0 "$plug_pid" 2>/dev/null || break; sleep 0.1; done
      kill "$plug_pid" 2>/dev/null || true   # still waiting for a marker that never came
      wait "$plug_pid" || { echo "audio-suite: $cfg: hotplug.py failed" >&2; guest=FAIL; }
      cat "$OUT_DIR/$cfg.hotplug.txt"
    fi
    # The WAV's header is only written when QEMU exits by itself (the guest's
    # restart); a timeout ends in a kill, which leaves it unsized.
    if ! grep -q "result=qemu-exited" "$harness_out" || grep -aq "\[audio\] Reboot returned" "$log"; then
      echo "audio-suite: $cfg: QEMU did not exit through the guest's restart" >&2
      guest=FAIL
    fi
    if [ "$skip_build" != 1 ]; then echo "$flavor" > "$OUT_DIR/runner.flavor"; fi
    skip_build=1; skip_cmake=1; built_flavor="$flavor"   # reused by this flavor's next run
    host=ok
    if [ ! -s "$wav" ]; then
      echo "audio-suite: $cfg: no WAV at $wav" >&2
      host=FAIL
    else
      python3 "$ROOT/tools/audio-suite/analyze.py" "${analyze_args[@]}" "$wav" | tee "$OUT_DIR/$cfg.analyze.txt" || host=FAIL
    fi
    # A failure in a run where QEMU says it dropped audio (the host stalled)
    # is run again, at most twice: a stall loses 42 ms of the capture, and the
    # 8 KiB QEMU then pulls at once overtakes a writer 30 ms ahead
    # (audio-manager), so the guest can see an underrun real hardware never
    # makes. Without that trace a failure is a failure.
    if { [ "$host" = FAIL ] || [ "$guest" = FAIL ]; } && grep -q "$overrun_trace" "$harness_out"; then
      continue
    fi
    break
  done
  [ "$guest" = ok ] && [ "$host" = ok ] || status=1
  summary+=("audio-suite: $cfg guest=$guest host=$host wav=$wav log=$log")
done
printf '%s\n' "${summary[@]}"
exit "$status"
