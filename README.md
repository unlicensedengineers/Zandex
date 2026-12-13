<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/readme/banner-dark.png">
    <img alt="Zandex: a graphical-first operating system with a calm desktop, a launcher that finds anything, and settings that say what they do." src="docs/readme/banner-light.png">
  </picture>
</p>

<p align="center">
  <a href="https://pkg.zandex.org/releases/latest/alpha"><b>Download the alpha</b></a> ·
  <a href="https://preview.zandex.org/docs/">Docs</a> ·
  <a href="https://pkg.zandex.org/releases/">All releases</a> ·
  <a href="https://github.com/unlicensedengineers/Zandex/issues">Report a bug</a>
</p>

<p align="center">
  <a href="https://github.com/unlicensedengineers/Zandex/actions/workflows/alpha.yml"><img alt="Alpha build" src="https://github.com/unlicensedengineers/Zandex/actions/workflows/alpha.yml/badge.svg"></a>
</p>

**Zandex** is a graphical-first operating system for x86_64 PCs, written from scratch by **Unlicensed Engineers**: its own kernel, its own desktop and its own apps, with ports of well-known tools (GNU bash and coreutils, curl, OpenSSL, TinyCC, NetSurf) for everything else. It boots with UEFI, runs one desktop that is designed twice, light and dark, and keeps every setting in plain words.

> **Zandex is in alpha.** It runs well in a virtual machine and on some real PCs, but it is not ready to be the only system on a computer you depend on. Every push to `main` is built and published as an alpha image on [pkg.zandex.org](https://pkg.zandex.org/releases/). Zandex was called InstantOS until December 2026; some internal names (`INSTANTOS.EFI`, `\EFI\InstantOS\`, `<instantos/*.h>`) still are.

## A look around

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/readme/launcher-dark.png">
    <img alt="The launcher: tap Super and type to find apps, files and settings" src="docs/readme/launcher-light.png" width="49%">
  </picture>
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/readme/windows-dark.png">
    <img alt="Snap layouts from the maximize button, the window switcher and four desktops" src="docs/readme/windows-light.png" width="49%">
  </picture>
</p>
<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/readme/settings-dark.png">
    <img alt="Settings, searchable by what a setting does" src="docs/readme/settings-light.png" width="49%">
  </picture>
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/readme/install-dark.png">
    <img alt="The installer, which shows what is erased before anything happens" src="docs/readme/install-light.png" width="49%">
  </picture>
</p>
<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/readme/appearance-dark.png">
    <img alt="Light and dark, every screen designed in both" src="docs/readme/appearance-light.png" width="49%">
  </picture>
</p>

<sub>Pictures from the Zandex design, which the system follows screen by screen (see <a href="docs/zandex-design-port.md"><code>docs/zandex-design-port.md</code></a>).</sub>

## What you get

- **The desktop**: a taskbar with pinned apps and a tray, a launcher (tap <kbd>Super</kbd> and type: apps, files, settings, or `>` and a command), snap layouts from the maximize button, <kbd>Alt</kbd>+<kbd>Tab</kbd>, up to four virtual desktops, notifications and a calendar, quick settings, screenshots, screen recording and a clipboard history.
- **Apps**: Files, Browser (NetSurf with tabs, a new tab page and downloads), Store, Terminal, Settings, Notes, Notepad, Mail, Calendar, Clock, Calculator, Weather, Music, Photos, System monitor, Wallpapers, plus Tiles and Cube.
- **A real command line**: GNU bash and the GNU core tools, `curl` with HTTPS, `tcc` and `make` to compile C on Zandex itself, and Zandex's own tools (`store`, `setting`, `notify`, `clip`, `audioctl` ...).
- **Accounts**: several people, each with a home folder, apps and settings, administrators and standard users, signing in with or without a password.
- **An installer** that puts Zandex on one partition next to Windows, makes your account and adds Zandex to the boot menu, and a **Store** whose catalog is signed (Ed25519) and checked on every install.
- **Light and dark**: every app, the desktop, the sign-in screen and the start-up screen.

### Not yet

No Wi-Fi, Bluetooth, NVMe or USB storage drivers; one language (English) and one keyboard layout (US); no automatic updates (you update from a newer image); no JavaScript in the browser; no sleep or battery support. The installer can't partition a disk or encrypt it yet. The full list is in the docs: [Known limitations](https://preview.zandex.org/docs/known-limitations/).

**Hardware:** UEFI with Secure Boot off; SATA (AHCI) disks; Intel Gen9/Gen12 graphics or any firmware framebuffer; wired Ethernet (Intel e1000/igb/I225, Realtek RTL8169/8125/8139, virtio-net, vmxnet3, PCnet, CDC-ECM USB adapters); Intel HD Audio. Details: [System requirements](https://preview.zandex.org/docs/system-requirements/).

## Try it

The quickest way is a virtual machine. Download the newest image from [pkg.zandex.org/releases/latest/alpha](https://pkg.zandex.org/releases/latest/alpha), then, with QEMU on Linux:

```sh
qemu-system-x86_64 -machine q35 -accel kvm -m 2G -smp 2 \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd \
  -cdrom zandex-*.iso \
  -vga none -device virtio-vga -device qemu-xhci -device usb-kbd -device usb-tablet \
  -device intel-hda -device hda-duplex -nic user,model=virtio-net-pci
```

Choose **Sign in** for the **Live** account; **Install Zandex** opens by itself. On Windows, a real PC from a USB stick, and installing: see [Try Zandex in a virtual machine](https://preview.zandex.org/docs/try-in-a-vm/), [Make a USB stick](https://preview.zandex.org/docs/usb-stick/) and [Install Zandex](https://preview.zandex.org/docs/install/).

## Build from source

Zandex builds on Linux (Ubuntu 24.04, also under WSL2). The submodules are required.

```sh
git clone --recurse-submodules https://github.com/unlicensedengineers/Zandex.git
cd Zandex
bash tools/ci/deps.sh        # the build tools (clang 20, cmake, meson, nasm, xorriso, mtools ...)
bash tools/build-world.sh    # the ports (mlibc, bash, coreutils, OpenSSL, curl, NetSurf ...), then the ISO
```

The image is **`build/iboot.iso`**. `build-world.sh` skips what is already built (`FORCE=1` builds it all again, `ONLY="bash netsurf"` just those steps); logs go to `~/zandex-world/`. After a change to the kernel, the desktop or an app, CMake alone is quicker:

```sh
cmake -S . -B build -G Ninja -DINSTANTOS_ENABLE_TCC=ON
cmake --build build --target iso
```

Run it:

```sh
./run.sh                                        # QEMU with KVM (USB_MODE=xhci|ohci|none, QEMU_SMP=N)
QEMU_ACCEL=tcg QEMU_DISPLAY=none ./run.sh       # headless, without KVM (WSL)
./run-win.sh                                    # from Git Bash on Windows: Windows' QEMU with WHPX
```

The kernel's log goes to `serial.log`. Both scripts pass `-no-reboot -no-shutdown` (for the test suites), so a restart pauses the VM instead.

**Tests** boot an image in QEMU and check what it does: `tools/run-os-testsuite.sh` (the feature suite, passes only with `fail=0`), `tools/run-net-suite.sh`, `run-thread-suite.sh`, `run-kbd-suite.sh`, `run-netsurf-suite.sh`, `run-audio-suite.sh`, and a `tools/run-*-smoke.sh` per feature. `QEMU_WIN=1` runs most of them with Windows' QEMU from WSL.

## The repository

| Path | What's in it |
| --- | --- |
| `src/`, `include/` | The kernel: memory, processes and SMP, the VFS (ext4, FAT32, read-only NTFS), AHCI, USB, networking, graphics (virtio-gpu, Intel Gen9/Gen12, VMware SVGA), ACPI, the system calls |
| `modules/` | Loadable drivers (`.idrv`): network cards and Intel HD Audio. See [`docs/idrv.md`](docs/idrv.md) |
| `outside/iboot/` | The UEFI boot loader and the start-up screen ([unlicensedengineers/iboot](https://github.com/unlicensedengineers/iboot)) |
| `outside/iUserApps/` | Everything in user space: the desktop (`graphics-compositor`), the system services, every app ([unlicensedengineers/iUserApps](https://github.com/unlicensedengineers/iUserApps)) |
| `outside/iUserApps/outside/ilibcxx/` | The C/C++ runtime and the UI library every app is built on ([unlicensedengineers/ilibcxx](https://github.com/unlicensedengineers/ilibcxx)) |
| `tools/` | The ports' build scripts, the test suites, `build-world.sh`, the NetSurf frontend (`tools/netsurf-port/`), CI helpers |
| `assets/` | Fonts, icons, wallpapers, cursors, the start-up screen's pictures, the Store's public key |
| `docs/` | Developer notes: system calls, mlibc, TinyCC, drivers, the design port tracker |

## Development

- Work happens on the **`zandex-design`** branch (here and in the submodules) and is merged into `main`. Push the submodules before the superproject, so every pinned commit exists.
- Every push to `main` or `zandex-design` is built on GitHub Actions ([`alpha.yml`](.github/workflows/alpha.yml)) and published to [pkg.zandex.org](https://pkg.zandex.org/releases/) as `0.1.0-alpha.<run>`.
- Apps, packages, themes and drivers reach the Store through [dev.zandex.org](https://dev.zandex.org/): see [Write an app](https://preview.zandex.org/docs/write-an-app/) and [Publish an app](https://preview.zandex.org/docs/publish-an-app/).
- Found a bug, or hardware that doesn't work? [Open an issue](https://github.com/unlicensedengineers/Zandex/issues) with the log (see [Report a bug](https://preview.zandex.org/docs/report-a-bug/)). Security problems go through the repository's Security tab, not a public issue.

## Licence

Zandex is free software under [the GNU General Public License, version 2](LICENSE): copy, change, share and sell it, as long as what you pass on comes with its source under the same licence. GPL-2 lets the kernel carry drivers from Linux. The ports and bundled projects below keep their own licences.

## Credits

Zandex stands on the work of the projects it ports and bundles, each under its own licence: [mlibc](https://github.com/managarm/mlibc), GNU bash, coreutils, make, sed, grep, gawk, tar, gzip, diffutils, findutils and m4, [ncurses](https://invisible-island.net/ncurses/), [zlib](https://zlib.net/), [OpenSSL](https://www.openssl.org/), [curl](https://curl.se/), [NetSurf](https://www.netsurf-browser.org/), libpng, libjpeg, [e2fsprogs](https://e2fsprogs.sourceforge.net/), [Lua](https://www.lua.org/), [TinyCC](https://repo.or.cz/tinycc.git), [stb](https://github.com/nothings/stb), and the [Inter](https://rsms.me/inter/) and [JetBrains Mono](https://www.jetbrains.com/lp/mono/) fonts.

---

<p align="center">
  <sub>© 2026 Unlicensed Engineers - (Un)serious software engineering. · A subsidiary of EVVECT V.O.F.</sub>
</p>
