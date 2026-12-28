# TODO

## POSIX Compatibility
- [ ] Add libc conformance tests.
  - [x] Keep focused `posix-smoke` tests for filesystem, `mmap`, pipe readiness, signal masks, pthread/semaphore primitives, and socket descriptor behavior.
  - [x] Add separate smoke binaries for each major POSIX area so regressions identify the failing subsystem quickly.
  - [x] Add mlibc test integration once the `instantos` sysdeps layer can run basic programs.
  - [ ] Add libc-test integration for the supported syscall and libc surface area.
  - [x] Port a small set of POSIX utilities that exercise real-world filesystem, process, terminal, and socket behavior.
  - [ ] Run the conformance suite in CI or a reproducible QEMU script with clear pass/fail artifacts.

### Remaining polish / follow-ups

- [ ] `df` device names: show a real device (e.g. `/dev/ahci0`) instead of `-` (currently `mnt_fsname` is the fs type).
- [ ] `shred`: smoke-test the multi-pass data-overwrite path (entropy/`/dev/urandom` already works).
- [x] FIFO edge cases: `poll()`/`O_NONBLOCK` on FIFOs, multiple concurrent readers/writers, SIGPIPE on write-to-closed-reader. (`O_NONBLOCK` read/write return `EAGAIN` instead of blocking; `fcntl(F_GETFL/F_SETFL)` toggles it per endpoint; write-to-closed-reader raises `SIGPIPE` and returns `EPIPE`. Covered by the FIFO block in `posix-smoke` `test_ipc()`.)
- [ ] Persistence: `/etc`, `/etc/mtab`, `/var/run/utmp` are RAM-seeded each boot; writes don't persist and `mtab`/`utmp` are boot snapshots. Add a live `/proc`-style view or FAT32 copy-back.
- [ ] utmp liveness: wire `pututxline` into the login/session flow so `/var/run/utmp` reflects real logins at runtime (currently a static boot seed).
- [ ] Expand the verified coreutils set and try a larger program (e.g. real GNU `make`, `grep`, or `coreutils` test suite).
- [ ] `sysinfo` and other `linux`-option sysdeps are unavailable because the mlibc linux option is disabled; revisit if a program needs them. (`getrandom`/`getentropy` work: `Sysdeps<GetEntropy>`, the kernel CSPRNG.)
- [x] `mmap` hints: `Sysdeps<VmMap>` drops a hint without `MAP_FIXED`, so it never replaces a mapping (the kernel still treats any address it gets as fixed).

## TCC Port

- [x] Port TinyCC (`tcc`) as the first on-system C compiler target.
  - [x] Define an InstantOS target/sysroot layout with headers, CRT objects, `libinstant.so`, and `/lib/ld-instantos.so`.
  - [x] Add initial fetch, sysroot, and gated build scripts for the TCC port.
  - [x] Cross-build `tcc` from the host as a native InstantOS user app before attempting self-hosting.
  - [x] Add a C-compatible CRT object for C programs that export unmangled `main`.
  - [x] Package `/bin/tcc` and `/bin/tcc-hello.c` into initrd when `INSTANTOS_ENABLE_TCC=ON`.
  - [x] Patch or configure `tcc` to emit InstantOS-compatible ELF executables and dynamic-linker metadata.
  - [x] Build or package `libtcc1.a` without executing target binaries on the host.
  - [x] Add the minimum missing libc/POSIX APIs needed by `tcc` and its runtime helpers.
    - [x] Add initial APIs found by the TCC build: `sys/time.h`, `gettimeofday`, `inttypes.h`, `fprintf`, `fputs`, `fdopen`, `execvp`, integer parsers, and basic local time.
  - [x] Support compiler output files, temporary files, include path lookup, and executable permissions on the InstantOS filesystem.
  - [x] Package a small C sysroot into the initrd or persistent disk image for in-OS compilation.
  - [x] Validate `tcc hello.c -o hello` inside InstantOS and run the produced binary. (`tools/run-tcc-smoke.sh`)
  - [x] Add smoke tests for preprocessing, compile-only, link, and run workflows. (`tools/run-tcc-smoke.sh`)
  - [x] Attempt building `tcc` inside InstantOS only after hosted `tcc` can build and run simple programs reliably. (tcc self-hosts in-OS, tcc2 == tcc3: `SELFHOST_FIXPOINT_OK`, `tools/tcc-selfhost`; also when built by the in-OS stage3 gcc, P7.3.)

## Hardware Acceleration

- [x] Benchmark scalar, SSE2, AVX2, and AVX-512 paths in QEMU and on real hardware before enabling each path by default.
      DONE 2026-11-19: `MemBench` syscall 162 + `tools/membench` (`run-membench-win.sh whpx|kvm|tcg`)
      time the kernel's memcpy/memset/memset32/memcmp variants (rep, SSE2, AVX2; there is no
      AVX-512 path, and neither CPU here has AVX-512). On the i3-6100 (WHPX) and a Xeon E5 v4
      (KVM) `rep movsb/stosb` (ERMSB) beat the SSE2 loops the kernel used by up to 2x at every
      size; under TCG it is 4-10x slower than SIMD. So the kernel now times rep/SSE2/AVX2 on 4 KiB
      at boot and keeps the fastest (`memory_calibrate_acceleration`, `[mem] memcpy: rep ...` in
      the log); memcmp uses AVX2/SSE2 from 32/16 bytes (it used a byte loop below 128).
      Found on the way: page faults did not save the program's vector registers, so a fault on a
      file-backed page (ext4's SSE2 memcpy) changed xmm0-3 under the program; fixed in
      `exceptionHandler`, checked by the suite's "page faults keep the program's SSE registers".
- [ ] Bare-metal check of the calibration on the PC: its `/kernel.log` shows the `[mem]` picks
      after the next boot of a kernel with it (WHPX already runs on that CPU).
- [ ] memset/memset32 between 64 and 256 KiB: AVX2 is 15-30% faster than rep there on both
      CPUs (rep wins below and above); a size-dependent pick could take it.

### More network drivers (2026-11-20)

- [x] vmxnet3 (VMware) and AMD PCnet (VirtualBox, older VMware): `vmxnet3.cpp`, `pcnet.cpp`.
- [x] Realtek RTL8125A/B 2.5G in `rtl8169.cpp`, checked on an RTL8125B model added to the custom
      QEMU (`tools/qemu-rtl8168`).
- [x] Intel I225/I226 2.5G as `Family::Igc` in `e1000.cpp`; QEMU's `igc` test device is its igb
      model under the I225-V's id, so the GPY PHY and 2.5G are untested.
- [x] USB Ethernet, CDC-ECM on xHCI (`usb_net.cpp`, `setup_usb_ethernet` in `xhci.cpp`), checked
      on QEMU's usb-net (patched in the custom QEMU to report the cable).
      All five pass `run-net-suite.sh` 156/156 (`QEMU_NIC=vmxnet3|pcnet|rtl8125|igc|usb-net`).
- [ ] USB Ethernet with vendor protocols: AX88179/178A (ASIX) and RTL8152/8153 without their ECM
      configuration (r8152's framing); RNDIS/NCM (phone tethering). No QEMU model for the first two.
- [ ] USB Ethernet: OHCI (only xHCI does bulk), more than one adapter, unplug while running.
- [ ] None of the new chips is on the PC (it has an RTL8168): a real RTL8125/I225/USB adapter check.

### Installed system + Limine (started 2026-11-20)

The PC boots Limine by default, with InstantOS, Windows and Arch Linux entries, and InstantOS
runs from an installed ext4 root instead of the initrd. The InstantOS side is checked in QEMU on a
PC-shaped GPT disk (`tools/boot/make-boot-disk.sh`: firmware -> iboot directly, no Limine there).
- [x] 1. Limine on the PC: `tools/install-limine-windows.ps1` (Administrator; backs the ESP up,
      `\EFI\Limine\BOOTX64.EFI` + `limine.conf` from `tools/boot/limine.conf` with the
      `arch-linux*.efi` it finds, iboot/kernel/initrd copied, `iboot.cfg` with the INSTANTOS
      partition's GUID, a "Limine" firmware entry put first, Windows Boot Manager kept).
      DONE 2026-11-21: the user ran it. Limine's own binary is in `build\limine` (v10.x-binary).
- [x] 2. iboot reads `\EFI\InstantOS\iboot.cfg` (`root=<partition GUID>`, `root=none`) and its
      load options (a Limine entry's `cmdline`), passed in `BootInfo::config` behind
      `kBootConfigMagic`; `BootConfig` in the kernel, `gptFindPartitionByGuid`. DONE 2026-11-20:
      iboot.cfg alone mounts root=, load options override it, a root= naming a non-InstantOS
      partition is refused and the usual rule picks one.
- [x] 3. Installed mode (`/.installed` on the root: its `/bin`, `/lib`, `/include`, `/netsurf`,
      not the initrd's, which stays as the rescue system; the ext4 boot self-test skips GPT
      InstantOS roots). DONE 2026-11-23 (step 6's installed boot).
- [x] 4. `mke2fs`/`e2fsck` (`tools/build-e2fsprogs.sh`, `tools/e2fsprogs/mke2fs.conf`: the
      driver's tested feature set), `/dev/diskNpM` for InstantOS partitions only
      (`DiskRegistry`), syscalls `PartitionList`/`PartitionSetType`/`PartitionMount` (165-167),
      `root=none` live mode, and `instant-install` (net-tools). DONE 2026-11-23. mlibc's `sync()`
      had no sysdep (a no-op); it is now `StorageSync` All, which also flushes the drives' caches.
- [x] 5. Logs under `/test/logs/` when it exists (log-saver; the installer makes it).
- [x] 6. End to end in QEMU (`tools/install-test/run-install-test.sh`, `QEMU_WIN=1` for WHPX:
      live boot installs onto the FAT32 INSTANTOS partition, the host checks the GPT type and
      e2fsck and puts the toolchain tarball on it, then the installed boot unpacks it with tar and
      builds and runs C and C++; PASSES 2026-11-23). On the PC: installed and booted 2026-11-23
      (Limine was not first in the firmware order: the script's id lookup matched {fwbootmgr}).
      The PC's partition was later found retyped to basic data (Windows showing it as F:), so it was
      refused as another system's: an ext4 volume labelled `InstantOS` on basic data now counts as
      ours too, and the test retypes, boots and reinstalls over it (2026-11-23). Reinstalling sets
      InstantOS's type again, so Windows drops the letter.
- [x] 7. Tools on the installed system: the GNU tools are in the initrd's /bin (all rebuilt with
      the corrected `strerror_r`/`fchmodat` answers), and the gcc toolchain comes with the PC's
      INITRD (`tools/make-pc-initrd.sh`, after the iso target; install-limine-windows.ps1 copies
      it): `instant-install` unpacks it. DONE 2026-11-23 in QEMU; on the PC pending.
      On the PC gcc said cc1plus was not found: the terminal's bash had no exported PATH (fixed, the
      terminal passes one; the install test set PATH itself and so missed it).
      Seen on the way, not fixed: under QEMU/WHPX with virtio-gpu a terminal line sometimes stays
      blank until something redraws it (the text is in the window's surface after a redraw).
      `instant-install --update diskNpM` (from the live entry) puts the image's system files and, when
      it is another one, the toolchain over an installed system and keeps everything else; the
      install test covers it (2026-11-23).
- [ ] 8. Files copied onto the installed partition from Windows (Ext2Fsd) are gone after a restart,
      with `Write-VolumeCache` too: Ext2Fsd or our journal replay, not known which. The boot log
      now says `[ext4] journal clean` or what was replayed.

### mbedTLS -> OpenSSL (started 2026-11-23)

OpenSSL 3.5 LTS (supported to April 2030; pinned 3.5.9 with its checksum). Shared
(`libssl.so.3`, `libcrypto.so.3` in `/lib/mlibc`), the `openssl` command shipped, headers and
libraries also in the gcc toolchain tarball.

- [x] 1. `tools/build-openssl.sh`: target `instantos-x86_64` (assembly, pthreads; no engines, async,
      QUIC, loadable modules, legacy provider) into the mlibc sysroot, bundled by CMake.
- [x] 2. Randomness from mlibc's `getentropy` only: the smoke's second program replaces it with one
      that fails, and every request for randomness must fail with it.
- [x] 3. `OPENSSLDIR=/etc/ssl`: `openssl.cnf`, and the CA bundle as `cert.pem`. 1-3 DONE 2026-11-23:
      `tools/run-openssl-smoke.sh` (QEMU_WIN=1) passes; nothing uses OpenSSL yet.
- [x] 4. curl on OpenSSL (same curl version). DONE 2026-11-23:
      the network suite with NET_INTERNET=1 is 170/170.
- [x] 5. libcurl and NetSurf (`NETSURF_USE_OPENSSL=YES`, `netsurf-ip-certificate.patch`: hosts that
      are IP addresses). DONE 2026-11-23: the NetSurf suite is 19/19, with bad certificates now.
- [x] 6. Tests: the self-test (1-3), the network suite's HTTPS tests (4), the NetSurf suite (5).
- [x] 7. curl 8.23.0, pinned by checksum (curl.se and GitHub serve the same file). DONE 2026-11-23:
      network suite 170/170, NetSurf suite 19/19.
- [x] 8. Headers and `-lssl -lcrypto` in `tools/make-dev-tarball.sh`; the install test builds and runs
      `/examples/openssl.c` in the OS. DONE 2026-11-23.
- [x] 9. mbedTLS removed (script, sysroot, every mention). DONE 2026-11-23.

### Kernel futexes and threads (started 2026-11-24)

mlibc's `FutexWait` is a yield and `FutexWake` does nothing, and Mesa has its own copy of that: a
thread waiting for anything spins through `Yield`, big kernel lock included. Wanted for Ladybird
(many processes and threads) and Node.

- [x] 1. Kernel: `FutexWait` (168), `FutexWake` (169), `src/cpu/syscall/futex.cpp`; feature-suite
      group "futexes" (46 checks). DONE 2026-11-24: the suite is 463/463 at 1, 2 and 4 CPUs (WHPX).
      Nothing in userland uses them yet. Found on the way and fixed: a driver module's `delayUs` never
      ended on one CPU without a TSC clock (WHPX), where the uptime stands still with interrupts off.
- [x] 2. A wake of many waiters spreads over the idle CPUs (`kickIdleCpu` kicked the first one each
      time and the others waited for their tick; `PerCPUData::idleKicked` now sends the next kick to
      another). DONE 2026-11-24: 3 CPUs under WHPX, until a thread runs on both other CPUs: 750-860 us
      before, 180-470 us after (host noise); at 4 CPUs 1.7-3.2 ms -> 1.0-2.3 ms, the first two
      threads at once and the third late, likely the 4-thread host (not proven: check on the PC, step
      8). The suite prints the times ("until all ran"); 465/465.
- [x] 3. Tests: feature-suite group "futex races and cost" (sleepers stay asleep through I/O and cost
      other threads nothing; wakes against timeouts, signals and kills; wake order; 96 words; shared
      pages). DONE 2026-11-24: 491/491 (1-2 CPUs), 493/493 (3-4) under WHPX, also TCG. 8 bugs put into
      the kernel on purpose are all caught (two of them only at 4 CPUs, being races). Beside 8 threads
      that wait by yielding, as mlibc's do, a syscall costs about 20 times as much at 4 CPUs.
- [x] 4. mlibc on them (`tools/mlibc/instantos-threads.patch` and the sysdeps): locks and condition
      variables make no syscall without contention and wake one waiter, semaphores fixed, pthread_kill
      and deferred pthread_cancel work, `getpid` in a thread is the process's (`GetTgid`, 170).
      `tools/run-thread-suite.sh` (new) passes at 1, 2 and 4 CPUs under WHPX, 2026-11-24.
- [x] 5. Mesa and libc++ on real futexes (`<instantos/futex.h>`; `thread_local` objects with destructors
      link now). Mesa's timed fence waits end (its shim's result was one util_queue ignored). DONE
      2026-11-24: softpipe GL and the C++ runtime pass in QEMU; iris and anv only on the PC (step 8).
- [x] 6. mlibc threads give back their stack and TCB on join and detach (some stacks are kept for new
      threads; a guard page below each); the kernel clears and wakes a word when a thread is gone
      (`ThreadExitNotify`, 171). 6000 joined threads leave 0 MiB behind. DONE 2026-11-24.
- [x] 7. libinstant's pthreads and semaphores, and the kernel's ThreadJoin, sleep too (native-threads in
      the thread suite). DONE 2026-11-24.
      Kernel bugs found by these tests and fixed, each with a check in the feature suite or the thread
      suite: threads had no saved vector registers (an interrupt, page fault or syscall left them the
      kernel's); fork from a thread was refused, its children and wait() now belong to the process; fork
      made other threads' kernel-made stacks (heap memory) copy-on-write; a process that exited while
      ended threads were not reaped yet never closed its files (a pipe's reader hung). mlibc's fd table
      was not thread-safe; kill() of no process said ENOENT; nanosleep below 1 ms did not sleep.
- [x] Regression 2026-11-24: threads pass (1, 2, 4 CPUs), feature 501/501 and 503/503, network 170/170,
      NetSurf 19/19, OpenSSL, GL; install test passed and keyboard 149/150 (a USB Shift+F5 lost once;
      50/50 on a rerun) before the last change (thread exit takes no lock). ISO and PC image built.
- [x] 8. On the PC (2026-11-24): gl-offscreen, vk-offscreen and drm-probe pass; gl-window 25.7 -> 29.7 fps,
      vk-window 24.9 -> 29.9 fps. CPU use was not measured. Now exactly every second vblank of 60 Hz:
      the compositor's frame (draw, glFinish, flip) takes more than 16.7 ms.
- [x] GPU clock (2026-11-26, confirmed on the PC: gl-window ~120 fps in auto/max, 79 at min; the
      compositor's GPU time per frame 25-45 ms -> 4-6 ms; the HD 530 runs 350-1050 MHz):
      `intel_gen9_rps.cpp` requests the maximum while requests run, the minimum after 250 ms idle;
      boot logs "[i915] GPU clock: MIN-MAX MHz ... now". Was: the Gen9 driver never sets one (no RPNSWREQ/RPS at all), so the HD 530 may run at its
      boot clock (350 MHz of 1050?). Not proven. First read RPNSWREQ (0xA008), RPSTAT1 (0xA01C) and
      RP_STATE_CAP (MCHBAR mirror 0x145998) in `gpu-test state`; then a gpu-test experiment that requests
      the maximum (i915's intel_rps.c, Gen9) and gl-window again.

### Shared memory (2026-11-24)

- [x] `SharedPages` (`include/memory/shared_pages.hpp`): MAP_SHARED|MAP_ANONYMOUS, `memfd_create` with seals
      (`MemfdCreate`, 172), `/dev/shm` for `shm_open`, and MAP_SHARED maps of `/tmp` files as one memory;
      futexes, pthread objects (pshared) and semaphores work in it between processes, a memfd goes over a
      socket. RamFS files are made of it, and an open one keeps its memory when its name is unlinked.
      PROT_NONE is enforced for pages not there yet, an mmap hint no longer replaces a mapping (mlibc),
      mprotect keeps shared pages shared. Feature suite 586/586 and 588/588 (8 bugs put in on purpose are
      caught), `shm_suite.c` in the thread suite 35/35, network 170/170, NetSurf 19/19, install, OpenSSL.
- [ ] Not done: MAP_SHARED of an ext4/FAT32 file is still a copy per process (written back); MADV_DONTNEED,
      mremap, MAP_FIXED_NOREPLACE, sem_open; PROT_NONE on a page already there leaves it readable.

### For Ladybird, still missing

- [x] More than 256 open files per process. DONE 2026-11-25: the kernel's handle table is made of
      chunks of 256 slots, made as needed, up to 131072 (was a fixed 1024, 40 KiB a process); a
      dup or open beyond it is EMFILE, a bad handle EBADF. RLIMIT_NOFILE is kept with the table
      (`GetRlimit`/`SetRlimit`, 177/178: 1024 and 65536 at first, inherited, kept across exec).
      mlibc's fd table is chunks of one page up to 65536 under the soft limit (lowest free fd, a
      hint so opening is not a scan from 3), the exec stash is made to measure, `poll` takes more
      than 64 fds and `select` all of FD_SETSIZE (`select` with no fds now sleeps). Feature suite
      638/638 (5000 handles, the ceiling, fork), `fd_suite.c` 28/28 in the thread suite (EMFILE at
      the limit, 9000 fds, dup2/F_DUPFD, poll on 2000, fork and exec keep them, 8 threads).
- [x] Signals at any time, with siginfo (below).

### Ladybird port (started 2026-11-25)

Ladybird `6c19e86` (2026-11-25), source in WSL `~/ladybird-port/src`. Decisions (user): build on
hippo; Rust through the prebuilt `x86_64-unknown-linux-musl` std linked against mlibc; a native
InstantOS front end (Ladybird's only desktop UI is Qt). About 30 Rust crates (LibJS parser, LibWeb,
IPC, GC, allocator), ~35 vcpkg dependencies (Skia, ICU, HarfBuzz, FreeType, fontconfig, FFmpeg,
libavif, libwebp, curl with HTTP/2-3, sqlite3, simdutf, mimalloc, llvm-libc, ...).

- [x] 1. Rust on InstantOS. DONE 2026-11-25: `tools/rust-port` (README.md), `rust-smoke` 30/30 in
      the thread suite on 1, 2, 4 and 6 CPUs (the VPS, KVM). std's musl build runs on mlibc through
      `compat.c` (the two types whose layouts differ: `pthread_attr_t`, `struct sigaction`) and the
      functions mlibc lacked (see README.md). Found on the way: SYSRET's SS lost its RPL on AMD
      (every AMD CPU crashed on the first interrupt in user mode: `STAR` 0x10 -> 0x13),
      `Sleep`/`poll`/sockets/`alarm` woke up to 1 ms early (`time_deadline_after_ms`), a loopback
      `accept` reported an 8-byte address of 0.0.0.0, `/proc/self/exe` (kernel), `FIONBIO`. The
      feature suite is green on AMD under KVM (638/638 at 1 and 2 CPUs, 640/640 at 4 and 6).
- [x] 2. The dependencies. DONE 2026-11-25: vcpkg with the `x64-instantos` triplet (clang 20, libc++
      and mlibc, CMAKE_SYSTEM_NAME Linux; `tools/ladybird-port`) builds all 61 libraries of Ladybird's
      vcpkg.json without Qt, D-Bus, ANGLE, Vulkan and libedit; `check-libs.sh` finds nothing
      undefined; `deps-smoke` (Skia, ICU, HarfBuzz, FreeType, fontconfig, curl, OpenSSL, sqlite, image
      codecs, mimalloc) 36/36 in the OS. Found on the way: advisory file locks
      (`src/fs/file_locks.cpp`: fcntl, OFD, flock), `Madvise` (179), connect to a closed loopback
      port hung, mlibc's pipe2 ignored its flags; `lock-suite` 73/73 in the thread suite. Known gap:
      MAP_SHARED of an ext4 file is a private copy per process (sqlite WAL between processes).
- [x] 3. LibJS. DONE 2026-11-25: `tools/ladybird-port/build-ladybird.sh` (source changes in
      `patch-ladybird.py`, Rust crates through `instantos-cargo`) builds `js` and `test-js-runtime`;
      `run-suite.sh` boots them from a root disk. LibJS's runtime suite passes with the JIT: 9262
      tests in 2376 suites, 0 failed, 33 s (4 CPUs, KVM). Found on the way: munmap/mprotect walked
      every page of a range and shot down the TLB for each (72 s, and the boot CPU out for up to
      6 s: now `NextMappedIn` and batches), RLIMIT_STACK read as unlimited.
      Not there: clone()-based spawn (posix_spawn instead, so die_with_parent is not honoured),
      pkeys, seccomp/landlock, libedit.
- [x] 4. All libraries and services. DONE 2026-11-25: `GUI=1 build-ladybird.sh Hub WebContent
      RequestServer ImageDecoder Compositor MediaServer AudioServer VideoDecoderServer SystemProbe`;
      `Hub --headless=screenshot|text URL` (the Hub needs no UI in headless mode) renders a local
      page, example.com and Wikipedia's "Operating system" (800x25218 px, images, scripts) over
      HTTPS in the OS. It wants `FONTCONFIG_FILE` (`fonts.conf`) and `SSL_CERT_FILE` in the
      environment. Found on the way: fstat of a socket, `memfd_create("")`. Left out: the sandbox
      (renderers run unsandboxed), crash reports, WebGL (no ANGLE), WebRTC (tokio wants epoll and
      eventfd), gamepads, audio output, notifications, process statistics, inotify (the system has it since 2026-12-28). Fonts cover
      Latin and Cyrillic only.
- [x] 5. The front end. DONE 2026-11-25: `tools/ladybird-port/ui` (README.md there): the browser in
      the window's process, tabs, address bar, page input, alerts, `<select>`, context menus, find,
      zoom, clipboard, on the desktop's UI library (new there: `Window::start/step/finish` for a
      program with its own loop, `TextBox` with 2047 characters, the clipboard and select-on-focus).
      `package.sh` stages `/opt/ladybird` (206 MB); the taskbar's Web tile starts it when installed,
      NetSurf otherwise. `run-ui-suite.sh` (real mouse and keys over QMP, KVM) 22/22. Found on the
      way: on a machine with the shared libc++ the compositor linked it and did not start (static
      now); images without NetSurf lacked mlibc's libdl/libm; `backtrace`/`backtrace_symbols`.
- [ ] 6. Real use, and the PC:
      - [x] memory: libraries are mapped, not read (`MLIBC_MAP_DSO_SEGMENTS`), and a file's pages are
        kept once for every process that maps it (`src/memory/file_cache.cpp`): the browser with two
        tabs takes about 450 MiB instead of 1,230 (2026-11-25). The main program and ld.so are still
        read by the kernel's loader, a copy each.
      - MAP_SHARED ext4 files shared between processes; use the system's epoll, eventfd and inotify (then WebRTC)
      - [x] sound (audio plan step 8, 2026-11-28): the AudioServer's `INSTANTOS` backend
        (`tools/ladybird-port/audioserver`) plays each tab's mix as an audio-manager stream (48 kHz
        stereo float, opened while it plays). `run-sound-suite.sh` on hippo (KVM): a WAV, Ogg/Opus,
        MP3 (both paused by script), a Web Audio oscillator and the WAV again, recorded from QEMU's
        HDA, each at its frequency, level and length, no gaps or clicks: 81/81. Open: the browser's
        first sound sometimes has a 7 ms gap 60 ms in (the media sink's 60 ms decoded ahead run out
        before its cold pipeline makes more; 3 runs in 5 with 10-30 ms before the backend's fill ramp,
        1 in 3 after). Not done: capture (getUserMedia), device choice from the page (audio-manager
        picks the output).
      - fonts for other scripts, text beyond ASCII in the UI library; cursor shapes; file pickers,
        prompt(), downloads
      - the sandbox; Skia on the GPU (Vulkan through Mesa's anv); WebGL
      - the PC: `instant-install` unpacks Ladybird from the PC INITRD (done). First run 2026-11-25:
        google.com did not resolve, 1.1.1.1 "SSL handshake failed", discord.com/login half loaded.
        Fixed the same day, reproduced with `tools/net-suite/pppoe/pppoe.sh` on hippo:
        `recvmmsg`/`sendmmsg` in mlibc (HTTP/3 crashed RequestServer), a UDP `connect` binds (QUIC's
        getsockname), path MTU discovery for TCP (the line is PPPoE, 1492 bytes), and a resolver that
        retries and tries every name server (the router there answers google.com with a referral:
        `netcfg dns 1.1.1.1 8.8.8.8`). Open: a second run on the PC.
      - speed (2026-11-26, measured with `kprof` on hippo behind `pppoe.sh`): wake-ups by channel,
        a 64 MiB set-associative ext4 block cache, faster mlibc memcpy/memset/strlen/memmove, word-wise
        frame search, a region hint for page faults: Wikipedia 3.7 -> 2.5 s, Google 3.3 -> 1.7 s,
        Discord 12.2 -> 6.5 s. 2026-11-26 round 2: the clock from a shared page (no syscall), ppoll
        without sigprocmask, lock-free TLS access, sequential anonymous fault-around, NMIs on their own
        stack: Discord 4.4-4.7 s. Next: page faults off the big kernel lock (a per-address-space lock
        around every mapping change), fewer reschedule IPIs, x2APIC (every xAPIC access is a VM exit),
        a name cache for path lookups; why page faults on a program's own CR3 broke the kernel
      - [x] Discord DM black page on the PC (2026-11-28): ~100 lazily loaded chunks on one HTTP/2
        connection to discord.com failed together after 81 s (curl 16 "Error in the HTTP2 framing
        layer", one 56). Our TCP never answered a zero-window probe: Linux (Cloudflare) probes a closed
        window with an empty segment at RCV.NXT - 1, every RTO doubling, and only an ACK says it
        opened. With the window update after a zero window lost (load, bursty loss) the connection
        froze; on hippo, Cloudflare probed such a connection 6 times over 2 minutes and then dropped
        it without a word (no RST in the next 8 minutes), so the browser kept multiplexing requests
        onto a dead connection until something reset it. Seen on the wire through `pppoe.sh` (every Cloudflare probe in 5 runs
        unanswered; all answered after the fix). Fixed in `processTcpSegment` (an ACK in reply, not
        counted as a duplicate ACK); net suite "TCP: a closed window and lost window updates" (the
        fake host's `PersistSender`): old kernel stalls at 260845 of 600000 bytes, now 1.4 s.
        Open: TCP keepalive (the socket options are accepted but nothing is sent, so a connection
        the peer dropped silently is noticed only when we send).
      - YouTube's player showing an error on the PC (2026-11-28): YouTube plays on hippo (KVM, real
        youtube.com): watch pages, ads, autoplay, Shorts, a seek, a background tab, AV1 480p
        (YouTube's default here: `decodingInfo` says AV1 1080p is smooth), VP9 720p/1080p, with 2 vCPUs
        and with the VM starved to under one core; a 2-minute network blackhole only stalls it. The
        one error seen: "Your browser can't play this video" on DRM titles (YouTube's "Free with ads"
        movies, which autoplay picked), since Ladybird has no EME/Widevine. The PC's log had no failed
        googlevideo request and no media error (Ladybird told only the page), but YouTube's own record
        (`yt-player-bandwidth` in localStorage) shows network interruptions of up to 40 s (143 s in
        that hour) and 3.5 s mean request delay, against none and 0.036 s on hippo: the PC's
        connections froze, which the zero-window fix above explains (a starved RequestServer closes the
        window). Media errors now go to the log (`[media] ...`, `patch-ladybird.py`). Engine gaps seen:
        `endOfStream("decode"|"network")` and a failed append do not error the media element
        (MediaSource.cpp FIXMEs), an append of garbage is ignored. Open: a PC run with both fixes; the
        i3-6100's CPU (1080p30 VP9 took ~0.8 of a hippo core, ~1.5 of the PC's, beside Discord)
      - one kernel fault seen once, under nested KVM on hippo (2026-11-25): a page fault with a user
        RIP, CS 8 and the flags of a syscall entry (or of the instruction before sysretq), in login's
        read; not reproduced

### Signals (2026-11-25)

- [x] Delivered at every return to user mode, also from interrupts and exceptions (a loop with no
      syscalls gets SIGINT/SIGALRM; the sender kicks the target's CPU), with Linux's x86-64 frame:
      `siginfo_t` (SI_USER/SI_TKILL/SI_KERNEL/CLD_*, fault addresses), `ucontext_t` with every
      register, the mask and the XSAVE image, below the red zone or on the sigaltstack. sigreturn
      restores all of it and returns by iretq. SA_SIGINFO/NODEFER/RESETHAND/RESTART; user faults
      run their handler (SIGSEGV/BUS/ILL/FPE/TRAP); dispositions shared by all threads; a process
      signal goes to a thread that does not block it; `Sigsuspend`/`Sigpending`/`Sigtimedwait`/
      `Tgkill` (173-176); `wait` reports deaths by signal (WIFSIGNALED); pipes return EINTR.
      Bugs found on the way: mlibc's masks were one bit off (blocking SIGUSR1 blocked "SIGKILL", so
      nothing), `SFMASK` left DF set in the kernel, the interrupt-time switch lost r12-r15 and loaded
      the wrong vector state, fork dropped the sigaltstack, `times()` was in ms against a 1 MHz
      `CLK_TCK`. mlibc's pthread_cancel checks siginfo again. Feature suite 620/620 (1, 2 CPUs),
      622/622 (4); `signal_suite.c` 32/32 in the thread suite (1/2/4 CPUs); OpenSSL smoke with
      `openssl speed` back in; 8 of 9 bugs put back on purpose are caught (not the SFMASK one: under
      WHPX the kernel's memcpy is the SSE loop, which ignores DF).
- [x] The WHPX guest's clock ran at 40-70% of real time. DONE 2026-11-25: WHPX shows neither the
      invariant-TSC nor the hypervisor bit, so the kernel counted PIT ticks (losing those that come
      with interrupts off); the TSC is now trusted on Intel Core+/AMD 10h+ as Linux does, and its
      RTC calibration bounds each second's edge (it was up to 0.5% off when the vCPU was
      descheduled at an edge). Net suite under WHPX 157/158 (RTT, NTP and link checks pass), keyboard
      147/147. Still failing there: "connect to a closed port" (slirp on Windows).
- [ ] Not done: real-time signals queue only once (one pending instance, as standard signals);
      `sigqueue`/si_value; no per-process CPU time (`times`/`getrusage` report 0); mlibc's `raise()`
      is `kill(getpid())`, so in a thread it may land on another one.

### Modular drivers: .idrv (started 2026-11-20, docs/idrv.md)

- [x] 1. Format, `tools/mkidrv`, the kernel loader and driver API v1, PCnet moved out of the
      kernel as `modules/pcnet` (`/lib/drivers/pcnet.idrv`). DONE 2026-11-20: net suite
      QEMU_NIC=pcnet 156/156 with the module. Found on the way: PCnet's 32 receive descriptors
      overflowed on the 64 KiB UDP echo's 45 fragments (dropped frames); now 128. Modules use the
      kernel's memcpy/memset through the API (rep is byte-by-byte under TCG).
- [x] 2. Loading at run time. DONE 2026-11-20: `ModuleList` (163) / `ModuleLoad` (164, root),
      `lsmod [-v]` and `modload FILE` (mlibc tools in `net-tools`), the root disk's `/drivers`
      scanned at boot before `/lib/drivers` (one module per name, so a disk module replaces the
      built-in one; `F:\drivers` on the PC), devices one module took not offered to another.
      Checks: feature suite 417/417 with the new `test_modules` (runtime load of the test module
      `modules/idrvtest` from the ext4 disk, ENOENT/EINVAL/EEXIST/ENODEV, a damaged copy, its API
      checks in the log) and 416/416 with `IDRV_ON_DISK=1` (taken from `/drivers` at boot); net suite
      QEMU_NIC=pcnet 159/159 with `lsmod`/`modload` run under bash.
- [ ] 2b. A NIC module loaded after boot only joins the registry: the stack keeps the NIC it has.
      Switching to it (or using several NICs) is for later.
- [x] 3. Move the NIC drivers out. DONE 2026-11-20: every PCI NIC driver is a module
      (`modules/{virtio-net,e1000,rtl8169,vmxnet3,rtl8139,pcnet}`), the kernel copies deleted.
      The API gained `irqRegisterMsix` and `random` (appended; `IDRV_API_HAS`); no timer or CPU
      routing was needed (`PCI::register*` balances interrupts itself). Net suite with each module:
      virtio-net (MSI-X), e1000, e1000e, igb, igc, rtl8168, rtl8125, vmxnet3 158/158, rtl8139
      157/157; feature suite 417/417. Found on the way: rtl8139 had WRAP backwards (every frame
      across the ring's end garbled: large transfers failed), and `VMM::VirtualToPhysical`
      ignored large pages, so `PCI::mapMemoryBar` on a BAR above 4 GiB (virtio's, at 1 TiB on
      q35) faulted the kernel; it now uses `VirtualToPhysicalIn`.
- [ ] 3b. USB class drivers as modules (USB Ethernet first): needs a USB API (bulk/interrupt
      pipes, control transfers, attach callbacks) in `IdrvKernelApi`.
- [ ] 4. Unloading: `exit`, and the kernel taking back interrupts, NICs and DMA a module registered.
- [ ] 5. W^X for modules: text read-only + executable, data no-execute, in their own kernel range.

### 1: Last Tasks

- [x] Audit the current ACPI implementation against the ACPI 6.0 specification, especially RSDP/XSDT/RSDT discovery, table revision handling, and checksum validation. (RSDP v1/v2 checksums, XSDT-preferred-over-RSDT selection, per-table signature+checksum+bounds validation, and pointer-plausibility checks verified; pure logic extracted to `include/cpu/acpi/acpi_tables.hpp`.)
- [x] Extend 64-bit GAS preference to any future FADT register consumers instead of reading legacy 32-bit fields directly. (PM1a/b control, PM timer, GPE0/1, sleep-control, and reset registers all prefer the 64-bit GAS form with a length-guarded legacy fallback; DSDT resolution prefers `xDsdt`.)
- [x] Add duplicate ACPI table handling and mapped-address bounds checks.
- [x] Fill gaps in the AML interpreter needed by ACPI 6.0 DSDT/SSDT device enumeration and power methods.
- [x] Review platform table support needed by current drivers, including MADT, MCFG, HPET, DSDT, SSDT, and FACS.
- [x] Add boot/test fixtures for representative ACPI 1.0, 2.0, and 6.0 firmware layouts to prevent regressions. (Host-side fixtures in `tools/acpi-fixtures/` build synthetic 1.0/2.0/6.0 firmware images and drive the shared parsing logic; run with `tools/run-acpi-fixtures.sh`.)

## Phase 7 - Full self-host: GCC rebuilds GCC in-OS (roadmap finish line)

Exit criteria (DONE): `SELFHOST_GCC_STAGE2_EQ_STAGE3` printed from a headless
in-OS run, plus the full regression suite green using the stage3 compiler's
world. Harness lives in `tools/gcc-selfhost/` (launcher + ISO builder + serial
oracle), mirroring `tools/tcc-selfhost`. Storage note: heavy build trees stay in
WSL; keep the Windows `build/` tree lean (C: is tight).

- [x] P7.0 In-OS build environment (foundation): in-OS gcc + GNU make + /bin/sh
      (+ sed/grep/tar/gzip) build a multi-file C project via a Makefile, run it,
      and do an incremental (`mtime`) + parallel (`-j2`) rebuild.
      Oracle: `GCCSELF_MAKE_OK`. (gcc-driven analogue of `tools/buildworld`.)
      DONE: `tools/gcc-selfhost/` (launcher.c + build-iso.sh); reuses the gcchost
      ext4 (gcc world) at run time. Verified headless: GCCSELF_MAKE_OK green
      (configure=sh+sed+grep+gcc, make clean+incremental+`-j2`, app 0 then 7).
- [x] P7.1 First rung - in-OS gcc rebuilds binutils: untar binutils-2.42,
      `./configure` (exercises sh/sed/grep + gcc compile/link probes), `make`,
      produce working as/ld; sanity-run them. Oracle: `GCCSELF_BINUTILS_OK`.
      Swap the new binutils in; gcchost C/C++/tcc ladders still green.
      DONE 2026-11-07 (local WHPX run 9, `launcher-binutils.c`): make rc 0,
      as-new and ld-new run. The swap-in is not done (below).
- [ ] P7.1 swap-in: install the in-OS-built binutils over the disk's
      cross-built ones and rerun the gcchost C/C++/tcc ladders on them.
- [x] P7.2 Main event - gcc builds gcc (3-stage bootstrap): stage1 (in-OS gcc)
      builds stage2, stage2 builds stage3; `make compare` (stage2 vs stage3
      objects) passes; compare final cc1 byte-wise (pin -frandom-seed /
      timestamps for determinism as with tcc2==tcc3).
      Oracle: `SELFHOST_GCC_STAGE2_EQ_STAGE3`.
      DONE 2026-11-09 (local WHPX run 11, `launcher-gcc.c`): compare stamp,
      2305 stage3 objects, stripped cc1/cc1plus equal, stage3 hello exits 7.
- [ ] P7.2 clean run: that pass was one build tree resumed across runs 5-11,
      with the disk patched between runs (egrep added, stage1 target libraries
      removed). All the fixes are in the scripts now; do one unattended run
      from a fresh disk (`make-gcc-disk.sh`): bootstrap, then P7.3's world,
      suite and ladders (roughly 15 h under WHPX).
- [x] P7.3 stage3 compiler rebuilds the OS userland (and optionally the kernel
      cross-image); os-testsuite 314/314 + all ladders green on the result.
      DONE 2026-11-19 (local WHPX, on the P7.2 disk): `make install` of the
      bootstrap tree puts stage3 in /usr (installed cc1/cc1plus == stage3's),
      then in-OS it builds ld-instantos, libinstant, the managers and apps
      (the cross build's ninja commands, make-world-src.sh), the suite's
      runner/helper, mlibc (459 commands + install), bash and tinycc (their own
      configure + make on that mlibc / a tcc sysroot from that userland):
      GCCSELF_WORLD_OK (launcher-world.c). On those binaries: os-testsuite
      391/391 (run-world-suite.sh), BASHFORK_RESULT_OK and SELFHOST_FIXPOINT_OK
      (run-world-ladders.sh; the ladders' own /bin/login drivers are still
      compiled by the cross). Not rebuilt in-OS: the kernel (PE/COFF, clang),
      the GNU tools of the build images, binutils (the disk's cross-built ones
      link everything). Fixed on the way: mlibc __freadptr/__freadptrinc
      (coreutils cut), Fchmodat AT_SYMLINK_NOFOLLOW; the stale AF_UNIX suite
      check.
- [ ] GNU tar run as root cannot extract a symlink: gnulib's fchmodat
      (REPLACE_FCHMODAT) sets the link's mode via openat(O_PATH|O_NOFOLLOW) and
      fstatat(AT_EMPTY_PATH), and the kernel cannot open a symlink itself, so
      tar exits 2 ("Cannot change mode to rwxrwxrwx"). P7.3 packs its world
      tarball with tar -h meanwhile. Needs O_PATH|O_NOFOLLOW opening the link
      (as Linux) + a suite check. Also: those errors print "Unknown system
      error" (gnulib's text when strerror_r gives nothing) for known errnos.
      mlibc's Fchmodat already returns EOPNOTSUPP for AT_SYMLINK_NOFOLLOW on a
      link (2026-11-19).
- [ ] Regression checks for the P7.3 mlibc fixes (`__freadptr` with an
      `ungetc`'d byte, `fchmodat(AT_SYMLINK_NOFOLLOW)` on a link): the feature
      suite is freestanding, so they belong in `posix-smoke`.
- [ ] Cross-cutting: every latent kernel/libc bug shaken out by configure/cc1
      gets a minimized permanent check in os-testsuite. Track WHPX/TCG soak
      performance (a full bootstrap is long); use serial-marker resumability.

## gcc in the everyday system

- [x] QEMU: the desktop image with gcc on its root disk (2026-11-19). `tools/make-dev-disk.sh`
      (the OS-built stage3 gcc + binutils + mlibc dev files + libstdc++ under /usr, make,
      coreutils, GNU text tools, /examples), `/bin/sh` in the initrd, mlibc's loader also
      searching /usr/lib. `tools/run-dev-smoke-win.sh`: C, C++ and make run inside the desktop
      (DEVSMOKE_C_OK / _CXX_OK / _MAKE_OK, 0 crashes). Interactive: `DISK_IMG=build/dev-disk.img ./run-win.sh`.
- [x] The PC: its InstantOS partition is an installed ext4 root (`instant-install`), which takes the
      toolchain tarball; the FAT32 driver writes long names too.
- [ ] `find`/`xargs` are only built on the build server; build them in WSL too
      (`tools/build-gnu-tool.sh find|xargs`) so the dev disk has them.
- [ ] A shortcut or icon for the terminal's compiler (e.g. open `/examples` in the file
      browser, or with Notepad).

## Store (started 2026-12-04, plans/store.md)

- [x] Design (Figma "11 · Store", 11a-11l)
- [x] `/bin/store`, the server on hippo, publish.py, keys; dependencies; user vs root installs; ratings
- [x] The window v1 (`/Apps/Store`): Home, kinds, item page, Library, search, install/remove/update/open/rate
- [ ] Themes and wallpapers: read `~/.config/themes` and `~/Pictures/Wallpapers`; Apply from the Store
- [ ] `~/.local/bin` on the terminal's PATH, `~/.local/lib` for the loader (a user's packages)
- [ ] Drivers: "For this PC" (match `devices=` against PCI ids), `modload` after install
- [ ] Touchpoints: start menu STORE results, toasts, the taskbar tile's progress, Settings › Installed apps, Files
- [ ] Updates when idle; pause/cancel a download; the space check before one; screenshots on item pages
- [ ] More items: GNU tools, curl, tcc, NetSurf, drivers split out of the image; Ladybird, gcc, Lua 5.4.8 (`tools/build-lua.sh`, `tools/run-lua-check.sh`) and Ninja 1.13.1 (`tools/build-ninja.sh`, `tools/run-ninja-check.sh`) are published
- [ ] Tiles (`outside/iUserApps/tiles`, the sliding number puzzle; `tools/run-tiles-check.sh` 21/21): not pinned, and its title bar and taskbar tile show the generic app icon (`title_icon_index` in `surface.cpp` knows a fixed list of titles; better: the bundle's own `app.json` icon); the PC has not run it
- [ ] ncurses 6.6 and readline 8.3 are published (`tools/build-ncurses.sh`, `tools/run-ncurses-check.sh`), Lua's prompt uses readline. Git 2.56.1 is published (`tools/build-git.sh`, `tools/run-git-check.sh` 32/32 from the Store; no Perl/Python commands, no ssh:// until an ssh client exists, no pager or editor in the OS yet). Next: nano, less, an ssh client
- [x] The Terminal as an xterm (12-04): `TERM=xterm-256color`, the emulator in `outside/iUserApps/terminal/src/vt.hpp` (81 unit cases; the same screens as tmux for vim, nano, less, a curses program, a shell and random sequences, `test/compare.sh`), the window checked in the OS by `tools/run-terminal-check.sh` (46 checks: colours and joined lines on screendumps, the alternate screen, a scroll region, the keys' bytes, the answers, the curses demo with its keys, a maximize). Since 2026-12-28: 5,000 lines of scrollback (the wheel, Shift+PageUp/PageDown/Home/End, a scroll bar, selecting and finding in it) and the mouse for programs that ask (modes 1000, 1002, 1003 and 1006; Shift keeps it for the window). Open: the window title from OSC 0/2, glyphs beyond the UI font's set (ASCII, Latin-1, a few symbols; others are a small box, wide ones too), italic, the keypad's application mode; the PC not tried
- [ ] mlibc: `ptsname()` and `tcgetwinsize()` have no InstantOS sysdep (they abort)
- [x] Unicode (12-04): the UI library draws any character (a glyph cache per font, fallback to the Noto fonts of `tools/fetch-fonts.sh`: symbols, maths, emoji, Chinese, Japanese, Korean, Armenian, Georgian, Thai), `TextEdit` and the terminal take wide and combining characters, mlibc's wide-character classes, case maps and `wcwidth` cover Unicode 15, its codeset is UTF-8 and `en_US.UTF-8` is a locale (`LANG` set in sessions); curses writes ✓ and →. Checks: `tools/run-font-fixtures.sh`, the Terminal check's Unicode part (58/58), ncurses 20/20
  - [ ] No shaping or bidi: Arabic, Hebrew and the Indic scripts are not drawn right (no fonts for them either); combining marks are placed by the mark's own glyph offset, not GPOS; emoji are monochrome, no sequences (flags, skin tones, ZWJ)
  - [ ] Inter is not kerned: stb_truetype's GPOS reader returns 0 for its pairs (extension lookups)
  - [ ] The terminal drops combining marks (a cell holds one code point)
  - [ ] A font's glyph cache only grows (a page of CJK text keeps every glyph until the font goes)
  - [ ] Typing: only the US layout; no keyboard layouts, dead keys or input methods
  - [ ] Collation and the other locale categories are the C locale's; no translations
  - [ ] The PC: try it by hand (`instant-install` copies `/System`, so an installed or updated system gets the fonts; the image grew by 24 MB, 10 MB packed)
- [x] A FIFO opened O_RDWR reads and writes (12-04: `PipeEndpoint::readWrite`; it was a read end that counted as a writer and never gave that count back; `test_fifo` in `tools/thread-suite/fd_suite.c`). A write to a pipe without a reader now fails with EPIPE (it reported 29, ESPIPE). Ninja's FIFO jobserver test passes on it (405 of 410), and `tools/run-ninja-check.sh` now checks such a FIFO itself.
- [ ] The PC: try it by hand (Ladybird and gcc from the Store on the installed system)

## V8, Node.js, then Chromium (started 2026-12-04)

The user's order: V8, Node.js, then a Chromium-based browser (YouTube refuses Ladybird itself).

- [ ] **content_shell's desktop check hangs about half the runs** (found 12-07, also on the 075d561 kernel without the VMO work, 2 of 4): the browser stops after "Fontconfig error: No writable cache directories" before starting any child, nothing more is logged, and one CPU triple-faults (QEMU with `-action reboot=shutdown,shutdown=pause` shows it in its power-on state while the other three run on). A triple fault means the double-fault handler (IST1) could not run either: page tables or kernel memory broken. Reproduce with `tools/chromium-port/run-desktop.sh` four times on hippo.

- [x] V8 13.6.233.17 cross-built on hippo (`tools/v8-port`), `d8` in the OS: start, basics, WebAssembly, the optimizing compilers, Intl (5/5, KVM).
- [x] epoll and eventfd in the kernel (`src/cpu/syscall/epoll.cpp`), 38 checks (`tools/epoll-test`), WHPX and KVM.
- [x] Node.js 24.23.0 (`tools/node-port`) builds and runs in the OS (12-04, KVM, 5/5): start, files, timers, zlib, crypto, modules, Intl; child processes, pipes, kill, signal handlers, worker threads; TCP, HTTP, fetch, UDP, unix sockets.
- [x] npm 11.21.3 in the OS (12-04): installs from the real registry over HTTPS (needed `preadv`/`pwritev`, `tools/mlibc/instantos-uio.patch`, and the `InetConfigured` sysdep for getaddrinfo's AI_ADDRCONFIG).
- [ ] Node, still open: `os.cpus()` is empty (no `/proc/cpuinfo`), start-up takes ~0.3 s without the snapshot.
- [ ] A loopback TCP stream's queue has no limit (a long write is queued whole, in 64 KiB pieces): add backpressure.
- [ ] A child's stderr printed nothing after exec in `tools/node-port/probe.c` (fd 2 kept, fds 0/1 a socket): look.
- [ ] Node's start-up snapshot (left out of the cross build; make it in the OS or under KVM).
- [ ] V8's own tests (mjsunit) in the OS; the V8 sandbox (off).
- [x] Store items `node` (node, npm, npx) and `libcxx` (its dependency: the shared libc++), made by `tools/node-port/make-item.sh` on hippo; `tools/run-node-check.sh` installs and checks them in the desktop image. They need a system from 12-04 or later (epoll, the libc fixes): the catalog has no minimum system version yet.
- [x] `tools/run-node-check.sh` 19/19 (12-04, WHPX): node from the Store with libcxx, the tests, a shell as a child, `npm install`, `npm run`, `npx`, https.
- [ ] A minimum system version per Store item. A `d8` item (only if wanted beside node).
- [ ] PC test.
- [x] Chromium 158.0.8127.107 cross-built on hippo (`tools/chromium-port`: `fetch.sh`, `build.sh [TARGET]`, `patch-chromium.py`), Linux x64 with mlibc through the Ladybird port's `instantos-cc`. content_shell (multi-process, sandbox off) and headless_shell run in the OS (12-05, KVM): `--dump-dom` and `--screenshot` of Wikipedia (with its images), YouTube's home page, Google.
- [x] HTTPS in Chromium: `recv(MSG_PEEK)` on IPv4 sockets consumed the bytes (Chromium peeks a pooled connection before reusing it), corrupting TLS streams; fixed 12-05, the net suite checks it (121/121). Received TCP checksums are now verified.
- [x] The `instantos` Ozone platform (`tools/chromium-port/ozone`, copied in by `build.sh`, named by `ozone_extra_path`; headless stays the default): compositor windows, input from the window's event queue (keys by HID usage, the pointer, wheel, focus, resize, close, capture bookkeeping that views relies on), software frames copied into the window's shared surface. `content_shell --ozone-platform=instantos --in-process-gpu --disable-gpu --no-sandbox --no-zygote URL` is a window on the desktop; `tools/chromium-port/run-desktop.sh python3 tools/chromium-port/desktop_check.py` (hippo, KVM) checks it 8/8: the first page, a typed URL (Wikipedia), the wheel, End, maximize, close. `input_probe.py`/`nav_probe.py` with `INSTANTOS_OZONE_LOG=1` (`DRIVER_CFLAGS='-DEXTRA_ENV="INSTANTOS_OZONE_LOG=1"'`) show every event.
- [x] The full `chrome` (Chromium's own browser UI: tabs, omnibox, menus) runs on the desktop through the instantos Ozone platform (12-06, KVM): `build.sh chrome`, no D-Bus or NSS (`chrome/instantos_stubs.cc`, patches), crashpad left out, menus/omnibox/tooltips as popup windows (`WindowFlagPopup`). `/cr/hello.html` loads and draws.
- [x] The 2-5 s freezes while Chromium starts (whole desktop, boot CPU's tick out): two kernel causes, fixed 12-06. The PMM tracked frames up to QEMU's reserved range at 1 TiB (544 MiB of tables, every failed search a 32 MiB scan under the lock), and exec read every PIE program whole into private frames (seconds per Chromium process, and 4 GiB ran out); PIE images are now demand-paged from the file cache. Feature suite 653/653.
- [x] Chromium in the Store (12-06): the app `chromium` (`/Apps/Chromium`, `tools/chromium-port/make-item.sh`), installed and started from the real Store by `tools/run-chromium-check.sh`.
- [x] GPU drawing in Chromium (12-06): ANGLE on Vulkan, frames read back into the window (`GLSurfaceEglReadback`); SwiftShader checked under KVM (WebGL 60 fps); the PC's anv path (`--use-angle=vulkan`, picked when `/dev/dri/renderD128` exists) not run yet.
- [x] Sound in Chromium (12-06): `media/audio/instantos` streams through audio-manager; the kernel's missing `FIONREAD` made the audio service read silence. `run-sound.sh` 4/4 (Web Audio, H.264+AAC video, MP3) under KVM.
- [x] Zero-copy GPU drawing in Chromium (12-06): `--use-gl=egl`, Mesa's EGL on the InstantOS platform, frames as dma-bufs to the compositor; the launcher's default with a GPU node. Falls back to the CPU without a GPU (checked in QEMU); the PC run (iris) is the user's.
- [x] The GPU process out of process: it draws into the browser's windows through the kernel's `WindowShare` (192; the owner process or one it started; `InstantOSDrawingTarget`), the launcher dropped `--in-process-gpu`; a crashed GPU process is replaced and the page draws on (`gpu_crash_check.py`, 8/8 under KVM: crash after 30 s, browser notices, new GPU process in 6 s), `--use-gl=egl` without a GPU node falls back to the CPU (`egl_fallback_check.py`, 4/4). Needed the kernel to close a dead process's sockets before its reap (Chromium reaps only after the Mojo socket's EOF). Store item ITEM_REV 4.
- [ ] Chromium, next: run the GPU paths on the PC (`egl`, then `vulkan`); YouTube with sound; the slow first start under WHPX (4 min to the first window with 2 vCPUs), `/proc/self/maps`, netlink; test the popups (menus, omnibox list, `pages/select.html`), real sites in chrome, the clipboard, the cursor shape, text input beyond the US layout, video and sound. Popups' rounded corners draw black (alpha forced opaque); bubbles cannot take the keyboard.
- [ ] The timer tick polls xHCI registers every tick under the big kernel lock: costly MMIO exits under nested KVM (8% of a Chromium start's samples on hippo); poll less often when the controller's interrupts work.

## Screen capture and sharing (started 2026-12-06)
- [x] Capture sessions in the compositor (`<instantos/capture.h>`): screen and windows, damage-only copies at a capped rate, nothing done without a session; GL backend reads back only the changed area. `tools/run-capture-check.sh` (WHPX).
- [x] Consent once per app and account (the question, `capture.allow.*` in the store), the taskbar's sharing button and popup with Stop, Settings › Privacy › Screen capture.
- [x] audio-manager loopback (`ia_open_monitor`) for system sound.
- [x] Recorder: Win+Alt+R, `/bin/screenrec` (OpenH264 + AAC in MP4 through the system FFmpeg), the bar with the time and Stop.
- [x] Chromium: WebRTC capturers on the API (getDisplayMedia, Chrome's picker); `tools/chromium-port/run-share.sh` (hippo).
- [ ] GPU-buffer (dma-buf) windows: captured as nothing yet (Chromium's zero-copy windows, gl-window, vk-window).
- [ ] The recording bar and the question are drawn into the scene, so recordings show the bar; leave our own overlays out of capture.
- [ ] Hardware H.264 encode (the HD 530's VME through Vulkan Video encode or VA) instead of OpenH264 on the CPU.
- [ ] Microphone into recordings and getUserMedia audio (no capture side in audio-manager yet).
- [ ] PC test: sharing in a real meeting site, a long recording.

## Kernel objects (started 2026-12-06, plans/objects.md)

- [x] Step 1: VMOs (`Vmo` 193) and handle rights (`Handle` 194: duplicate, replace, send, info), `<instantos/vmo.h>`, mprotect limited by the handle's rights; feature suite `test_vmo` 63/63.
- [x] Step 2: VMO children: snapshots (copy-on-write, "at least on write") and slices; commit/decommit/zero ranges; feature suite `test_vmo_children` 50/50.
- [ ] Private anonymous memory and fork on VMO children (needs step 4's mapping records); physical VMOs (device memory, the audio ring, GEM objects) when something needs them.
- [x] Step 3: file VMOs: `vmo_from_fd` of a regular file (the `FileCache` as the pager), read-only, snapshots as private copies; feature suite `test_vmo_files` 24/24.
- [ ] Step 4 (VMARs), in stages: (1, done 12-06) every mapped object knows its mappings; (2, done 12-06) snapshot mappings borrow the parent's pages until written; (3, part done 12-07) one VMO per file, file writes reaching it and its mappings, read-only MAP_SHARED file mappings on it; private file mappings and exec move with (4), which brings fork-safe snapshots; writable MAP_SHARED file mappings need writeback from the VMO; (4a, done 12-07) strict snapshots (hidden parents); (4b, done 12-07) merging a hidden parent into its last child, private file mappings and exec's PIE images as snapshots of the file's object, fork's copies of them (private anonymous memory to follow after measuring Chromium's memory and start time); (5) the `Vmar` syscall.
- [ ] mmap of a file and exec through file VMOs, and file writes reaching the pages VMOs took (both need step 4's mapping records).
- [ ] Step 4: VMARs in place of the `VmaRegion` list.
- [ ] Step 5: object signals and ports; poll and epoll on top.
- [ ] Step 6: channels (bytes and handles) in place of the service IPC queues, `SharedGrant` and SCM_RIGHTS' path.
- [ ] Step 7: processes, threads and jobs as objects.
- [ ] Native users: move `SharedAlloc`/`SharedGrant` users (audio-manager's rings, settings-manager's page, capture's slots) to VMOs.

## Linux drivers (started 2026-12-09, plans/linux-drivers.md)
- [x] Step 1: the LinuxKPI layer (`modules/linuxkpi`), Linux 6.12.121 sources
      (`tools/linux-port/fetch-linux.sh`), `add_linux_module`.
- [x] Step 2a: net_device -> NetDevice; Linux's 8139cp drives QEMU's rtl8139
      (`QEMU_NIC=rtl8139 IDRV_ON_DISK=1`: feature suite 845/845, net suite 121/121).
- [x] Step 2b: AF_NETLINK + generic netlink controller in the kernel; modules
      register families (`genlRegister`); Linux's net/netlink.h + nlattr.c over
      the layer's genetlink (`modules/linux-genltest`);
      `tools/linux-port/run-netlink-check.sh` 29/29.
- [x] rtnetlink links for modules' interfaces (RTM_GETLINK/SETLINK, RTM_NEWLINK
      events; `netifRegister`) and SIOC* interface ioctls on sockets. Addresses
      and routes (RTM_GETADDR/GETROUTE) still answer empty.
- [x] Step 3a: `linux-wireless` (cfg80211 with nl80211, mac80211, mac80211_hwsim)
      in the system image; hwsim's radios only with `/drivers/mac80211_hwsim.conf`
      on the root disk; `tools/linux-port/run-hwsim-check.sh`: 2 radios, wlan0/wlan1.
- [x] Step 3b: hostapd + wpa_supplicant 2.11 (`tools/linux-port/build-hostap.sh`,
      libnl-tiny patched for mlibc's recvmsg) WPA2-PSK across the radios
      (`WPA=1 tools/linux-port/run-hwsim-check.sh`, 11/11).
- [ ] mlibc: `if_nametoindex`/`if_indextoname` sysdeps, and recvmsg's address
      length and MSG_TRUNC (hostap works around them for now).
- [x] Step 3c: several interfaces in the IPv4 stack (per-interface address, DHCP,
      ARP, link; routing by bound address, link, then the primary one;
      SIOCSIFADDR/SIOCGIFADDR); DHCP, ping, UDP and TCP across the hwsim radios.
- [ ] A routing table (RTM_NEWADDR/RTM_NEWROUTE, `ip`), per-interface DNS.
- [x] Linux NIC modules (8139too, 8139cp) in the system image; they load after
      the native ones, which keep the devices they take.

## Linux Ethernet drivers (started 2026-12-14, plans/linux-ethernet.md)
- [x] Step 1: Linux's e1000, e100, tulip and ne2k-pci as TEST modules
      (`QEMU_NIC=e1000|i82559er|tulip|ne2k_pci IDRV_ON_DISK=1`): feature suite
      861/861 with each, network suite fail=0 with each (e1000 164/164, e100
      158 + 1 gap, tulip 158 + 1 gap, ne2k 151 + 4 gaps). The gaps are QEMU's
      models: tulip, eepro100 and the NE2000 never report a pulled cable, and the
      NE2000 drops what overflows its 13 KiB on-card ring (slirp's bursts).
      Layer fixes on the way: Ethernet devices registered during a probe are
      opened after it returns (e100 makes its DMA pool after register_netdev);
      a full TX ring is reaped in the send path instead of dropping the frame;
      DECLARE_DELAYED_WORK's timer gets its callback when queued (cfg80211's
      60 s reg_check_chans jumped through NULL); page-fragment receive skbs
      (netdev_alloc_frag, build_skb) are copied out whole.
- [x] Step 2: phylib. Linux's PHY core and MDIO bus (`PHYLIB` modules) on a
      driver core in the layer (`src/driver.c`); `linux-phytest` (a BCM5461
      model driven by Linux's `broadcom.c`) passes 20/20: autonegotiation to
      1000/full, a pulled cable, the cable back, stop and disconnect. Jiffies
      is refreshed before a module's init (it read 0 there).
- [x] Step 3: ethtool. `SIOCETHTOOL` (the read commands, Linux's layouts and
      mask handshake) goes to a new `IdrvNetOps.ethtool` op (`size` replaces
      the reserved word, so old modules keep working); the layer answers from
      the driver's `ethtool_ops` (`src/ethtool.c`), the kernel answers driver,
      link and MAC for every other NIC. `NetLinkInfo` (197) carries driver,
      speed and duplex to Settings › Ethernet (and its Advanced page); netcfg
      prints them. The network suite asks every NIC: e1000 176/176 (1000 Mb/s
      full, 46 statistics), e100 167 (100 Mb/s), tulip 165, ne2k-pci 158 (no
      link settings in those drivers), native virtio-net 171. Not yet seen
      on screen: netcfg's new lines (the suite checks them only on a build with
      bash) and the Settings rows.
- [x] Step 4 (QEMU half): tg3 (with broadcom.c as a LIBRARY, whose
      `module_init` is now `lkpi_libinit_<file>` for the glue to run), alx
      (with Linux's `drivers/net/mdio.c`) and atl1c are image modules in
      `/System/Drivers`; tg3's four `tigon/` files and their licence come from
      linux-firmware 20261124 (`tools/linux-port/fetch-firmware.sh`, pinned by
      SHA-256, a build-world step) as `/System/Firmware`. The layer gained VPD
      reads (the capability's address/flag protocol and Linux's parsers),
      PTP as with `CONFIG_PTP_1588_CLOCK` off, MSI-X that refuses (MSI then),
      DMI matching nothing, `mul_u64_u64_div_u64` by mul/div, Linux's
      `ETHTOOL_COALESCE_*` values (they were wrong). In QEMU they load, find no
      device and drop; feature suite 861/861 with phytest 20/20, network 171.
      Open: the PC test on a machine with one of the chips (log `tg3`/`alx`,
      DHCP, `netcfg`); `pci_get_device` finds nothing, so tg3's bridge quirks
      for 5701/5704 on old chipsets are not applied.
- [x] Step 5: the USB core. xHCI hands a driver module whole devices
      (`usbRegister` and eight more at the API's end, `docs/idrv.md`: control
      transfers, configurations, alternate settings, queued bulk/interrupt
      transfers split at page boundaries, cancel, clear-halt, reaping, an
      `event` op from the interrupt); a device the built-in CDC-ECM driver
      would take waits for the boot modules (`usbmod::settle`) and goes to it
      only if none took it. `modules/linuxkpi/src/usb/core.c` is Linux's USB
      API on it (matching, configuration choice, interfaces, URBs, anchors,
      the synchronous calls, strings, CDC header parsing); the layer queues
      frames while a driver's queue is stopped (Linux's qdisc, sent from the
      pump). `linux-cdc-ether` (usbnet.c + cdc_ether.c, TEST) drives QEMU's
      usb-net: network suite 171/171 (one GAP: QEMU reports no speed), the
      built-in ECM still 171/171 without the module, feature suite 861/861,
      virtio-net 171. Open: `usb_reset_device` is EOPNOTSUPP,
      USB modules stay loaded with no device, an unplugged device's structures
      are not freed, no isochronous transfers, hubs below the root port untried.
- [x] Step 6 (QEMU half): `linux-r8152` (RTL8152/8153/8156; its device
      driver's choice of configuration runs, so RTL8153s leave CDC-ECM for
      vendor mode; rtl_nic firmware + LICENSE.r8169 in `fetch-firmware.sh`,
      checked with the layer's new SHA-256 shash, `CRYPTO` option),
      `linux-ax88179`, `linux-cdc-ncm` (cdc_ether.c as a LIBRARY for its
      helpers, ECM stays the kernel's) and `linux-asix` (Linux's phylink,
      swphy and the ASIX PHY) are image modules. Layer: minimal ACPICA types,
      PM notifiers, `dev_get_tstats64`, `dev_set_mac_address`, frames with page
      fragments copied out when passed up (r8152 reuses its buffers). In QEMU
      they load, take nothing, and usb-net still goes to the built-in ECM
      (171/171), cdc_ether test 171 (1 GAP), feature 861/861, virtio 171.
      Open: no dongle tested (no usb-host passthrough at hand; PC test by the
      user: plug one in, `dmesg | grep -i 'r8152\|ax88179\|asix\|cdc_ncm'`,
      DHCP, `netcfg`); r8152's receive pages leak at each interface close
      (`put_page` does nothing).
- [x] Step 7 (built, no hardware): `linux-ixgbe` (Intel 82598/82599/X540/
      X550, 47 ids; with NETLINK for its bridge ops and PHYLIB for the X550's
      MDIO bus), `linux-atlantic` (Aquantia AQtion), `linux-sky2` (Marvell
      Yukon-2) and `linux-bnx2` (Broadcom NetXtreme II; its MIPS/RV2P firmware
      and LICENCE.bnx2 in `fetch-firmware.sh`) are image modules. Layer: XDP,
      BPF and AF_XDP as stubs (`lkpi/xdp.h`: programs never attach), a
      one-CPU `cpumask_t`, tc/mqprio/u32 offload types (never asked), UDP
      tunnel tables (empty), VPD reads, SR-IOV ndo ops and `sriov_configure`
      (never called), `eth_get_headlen`, multi-page blocks remembering their
      order. QEMU emulates none of them: they build, pass the loader's checks
      and stay out of the way (feature 861/861, virtio-net 171, usb-net ECM 171,
      cdc_ether 171 with 1 GAP). Open: none ran on a device; Hyper-V's netvsc
      not done (the plan's "only if Hyper-V matters").

## Desktop polish (paused 2026-10-28)

The taskbar (tiles per app, tray, clock) and frames were redone since (Aster). Left:

- [ ] Live clock: the compositor blocks in `queue_receive` with no timeout, so
      the taskbar clock only redraws when something else changes (the greeter
      has a tick thread; the desktop does not). Wake once a minute (on the
      minute) and redraw just the clock.
- [ ] Apps follow their window's size: the UI library handles `Resized` (new
      surface, `on_size`, relayout), so the terminal (`TIOCSWINSZ`), file
      browser and wallpaper picker do. Left: NetSurf (`NSFB_EVENT_RESIZE`;
      `libnsfb/instant.c` drops window resize events).
- [ ] Keyboard window management: Alt/Super+Tab, Super+Up/Down
      (maximize/restore/minimize), Alt+F4; double-click a title bar to
      maximize; keep windows from being dragged off screen. (The compositor's
      shortcuts are Super+T/F/B/C/W/L/V, Ctrl+Esc, Ctrl+Shift+Esc, PrintScreen
      and Win+Alt+R. Maximize already stops 12 px above the taskbar.)
- [ ] Display: the wallpaper is dithered (also under TCG); under WHPX the
      picture was ~960 px wide with `setScanout failed`; `-vga none` stalls
      the boot after `[iBoot] Framebuffer acquired.`
