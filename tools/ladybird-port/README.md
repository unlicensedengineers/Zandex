# Ladybird on InstantOS

Ladybird `6c19e861617a` (2026-11-25), cross-built on Linux (hippo, see `CLAUDE.md`) for mlibc and
LLVM's libc++, and run in the OS from the app bundle `/Apps/Ladybird` (its tree in `stuff/`, `ladybird.app` starts it; it was `/opt/ladybird`). State and plan: `TODO.md` "Ladybird port".

## Building

In `$PORT` (default `~/ladybird`): `src` is the Ladybird checkout, `vcpkg` vcpkg at Ladybird's
baseline. `build/mlibc-root` needs `tools/build-mlibc.sh` and `LIBCXX_FULL=1 tools/build-libcxx.sh`.

| script | what it does |
|---|---|
| `build-deps.sh` | vcpkg with `triplets/x64-instantos.cmake`: 61 libraries (Skia, ICU, curl, FFmpeg, ...) into `$PORT/installed`. `make-manifest.py` takes Ladybird's list without Qt, D-Bus, ANGLE, SDL, libedit, and adds `vulkan-loader` (Ladybird's `vulkan` port is empty: Linux has a loader); Skia's Vulkan feature is on, FFmpeg's stays off |
| `check-libs.sh DIR` | what a directory of libraries needs and nothing defines |
| `build-ladybird.sh TARGET...` | patches, configures, builds (`GUI=1`: with LibWeb, the services and the front end, in `build-gui`; `RECONFIGURE=1` after a CMake change; `KEEP=0` goes on after errors; built with Vulkan, `VULKAN=0` without; CMake is given `/opt/tools/bin`'s ninja, since the system's 1.11 rewrites 1.13's build log in a format 1.13 throws away, which rebuilds everything) |
| `package.sh STAGE` | the bundle `/Apps/Ladybird` (`app.json`, `ladybird.app` from `outside/iUserApps/bundle-launcher`, the icon, the stripped tree in `stuff/`), about 206 MB (`TARBALL=` packs it) |
| `run-suite.sh "PROGRAM ARGS"...` | boots InstantOS headless with the programs on its root disk; all must exit 0 |
| `run-desktop.sh COMMAND` | the desktop with the browser on `URL` (`LADYBIRD_CFG=gpu`: the disk's `/ladybird.cfg`, which in QEMU checks the CPU fallback; `NETDEV=tap,...` with `tools/net-suite/pppoe/pppoe.sh`: the guest's own TCP on the real internet instead of slirp) |
| `run-ui-suite.sh` | the desktop suite: `drive.py` works the browser with mouse and keys (22 checks) |
| `run-sound-suite.sh` | sound: `sound_drive.py` plays a WAV, Ogg/Opus, MP3 and Web Audio through an HDA codec QEMU records, and checks the recording (81 checks) |

How the pieces fit:

- `instantos-cc` (and `instantos-c++`, a link to it): clang for `x86_64-unknown-linux-musl`, so
  everything sees an ordinary Linux compiler, with mlibc's headers, loader and libraries instead of
  musl's and `-D__INSTANTOS__`. `include/` holds the Linux headers mlibc lacks; their functions are in
  mlibc's InstantOS sysdeps (`sysdeps.cpp`, `linux_compat.cpp`).
- Rust crates are built for `x86_64-unknown-linux-musl`. `instantos-cargo` (Ladybird's `RUST_CARGO`)
  then sends a crate library's pthread_attr and sigaction calls to `tools/rust-port/compat.c`
  (`librust-compat.a`, which `instantos-cc` links into everything). `build-ladybird.sh` checks it.
- `patch-ladybird.py` holds every change to Ladybird's source; each must match exactly once, and a
  file is written only when it changes (its date is what makes ninja compile half the tree again).
  `AK_OS_LINUX` is defined, `AK_OS_INSTANTOS` too; `not_linux(...)` names the files whose Linux parts
  are kernel interfaces InstantOS lacks (seccomp, Landlock, pidfds, `/proc`). It also logs media errors
  (`[media] MediaError N: ...`, a failed MSE append, a page's `endOfStream("decode"|"network")`), which
  Ladybird reports only to the page: a player's "An error occurred" then has its cause in the kernel log.
- `ui/` is the front end, copied to `UI/InstantOS`: `main.cpp` (the browser: `WebView::Application`
  and a `ViewImplementation` per tab, in the process that has the window, as Ladybird does on Windows)
  and `Chrome.cpp` (the window, on the desktop's UI library, whose sources are built here against
  mlibc; `Chrome.h` between them has plain types only, since ilibcxx's names live in `std`). It runs on
  LibCore's event loop: the window's event queue is an fd, and `ui::Window::step()` does what there is.
  Frames are Ladybird's shared bitmaps, copied into the window. `--headless=...` works without a window.
- `audioserver/` is the AudioServer's sound backend (`LADYBIRD_AUDIO_BACKEND` `INSTANTOS`), copied to
  `Services/AudioServer`: each tab's device stream is a stream of InstantOS's audio-manager
  (`<instantos/audio.h>`, which `tools/build-mlibc.sh` installs in the sysroot), 48 kHz stereo float,
  so audio-manager mixes it without resampling. A thread per stream makes every call: it keeps the
  ring up to 40 ms full (the mixer's target latency; a new stream starts at 20 ms and grows to it, or the
  first sound of a page had a gap 60 ms in), sleeping on the ring's futex, and tells the mixer when
  a buffer will be heard (what is queued plus audio-manager's device latency). The stream is opened on
  resume and closed on suspend (drain: `ia_drain`, then the device latency; discard: closed at once),
  so audio-manager gives the device back while nothing plays. Without audio-manager the tab plays into
  nothing (Ladybird's null output); if a stream cannot be opened, the callback runs at the clock's pace
  and opening is tried again every second. Playback only.

## Vulkan

vcpkg installs Vulkan-Headers, Vulkan-Loader 1.4.363.0, VulkanMemoryAllocator 3.5.0 and Skia with its Vulkan backend, and
Ladybird is configured with `HAS_VULKAN` (`USE_VULKAN_DMABUF_IMAGES` stays off: `patch-ladybird.py`; dma-buf images need
FFmpeg's Vulkan parts and libdrm and come with `plans/ladybird-gpu.md` step 3). At run time the loader is the system's
`/lib/mlibc/libvulkan.so.1` (`tools/build-vulkan-loader.sh`, the same version; `package.sh` does not ship vcpkg's), which
finds Mesa's anv through `/etc/vulkan/icd.d/intel_icd.x86_64.json`. `/bin/vk-probe` checks it: on the PC it lists the HD 530
and the extensions `VulkanContext.cpp` asks for; in QEMU it says `no Vulkan device` and exits 2.

How pages are painted is opt-in for now: frames painted on the GPU are read back into the shared bitmaps the window copies
(the front end calls `set_presents_from_cpu_memory`), a synchronous GPU wait per frame, so the CPU stays the default.
`ui/main.cpp` reads `LADYBIRD_PAINTING` (`gpu` or `cpu`), else the last `gpu` or `cpu` word in `/ladybird.cfg` at the
root of the disk, and passes `--force-cpu-painting` for `cpu`. With `gpu`, Ladybird's own rules decide: the SystemProbe
process describes the GPU through Vulkan, no device turns `gpu_painting` off, a Compositor that crashes three times on
the GPU goes on on the CPU. `patch-ladybird.py` adds a test draw: the Compositor keeps its Vulkan context only once a
64x64 draw on it reads back right (a GPU that fails, hangs, which our i915 port ends after 2 s, or is lost leaves the
CPU path), and Skia refusing the device drops the context instead of a VERIFY. The kernel log says what happened:

    [gpu] ladybird: GPU painting, decided by /ladybird.cfg (gpu or cpu: LADYBIRD_PAINTING, or /ladybird.cfg)
    [gpu] Browser: the Compositor starts with gpu_painting on, before the system probe reported
    [gpu] Browser: the system probe reported: gpu_painting on (Enabled); the system probe found Intel(R) HD Graphics 530 (SKL GT2) (8086:1912, ...)
    [gpu] Compositor: painting through Skia on Vulkan: Intel(R) HD Graphics 530 (SKL GT2) (8086:1912, Vulkan 1.3.x), test draw read back in N ms

(the first Compositor may start from the facts cached by the last run, and is restarted if the probe disagrees), or, on
the CPU, `gpu_painting off (Disabled by user)` / `(Unsupported: No Vulkan device was found)` and `[gpu] Compositor:
painting on the CPU: ...` with the reason. The browser's targets are `ladybird` and the services (`all` stops at
WebRTCClient and LibTest, which are not ported, and makes utilities `package.sh` would ship).

## Not there

The sandbox, crash reports, WebGL (ANGLE), WebRTC (tokio: epoll, eventfd), gamepads, audio capture,
notifications, process statistics, file watching, downloads' "ask where", prompt(), file, color and
date pickers, cursor shapes, text in the window beyond ASCII, one browser per profile.
