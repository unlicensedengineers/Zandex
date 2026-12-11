#!/usr/bin/env bash
# Games and their SDL2 libraries for Zandex (plans/ports.md step 3), each a
# Store item in build/<name>/item, libraries also into the sysroot:
#   sdl2-mixer  SDL_mixer 2.8.2 (WAV, Ogg Vorbis, FLAC, MP3, MIDI through Timidity)
#   sdl2-net    SDL_net 2.4.0
#   opentyrian  the app /Apps/OpenTyrian: OpenTyrian with the freeware Tyrian 2.1 data
#   scummvm     the app /Apps/ScummVM: ScummVM with the freeware Beneath a Steel Sky
#   mgba        the app /Apps/mGBA: the Game Boy (Advance) emulator, no ROMs
#   freedoom    the app /Apps/Freedoom: Chocolate Doom 3.1.1 with Freedoom
#               0.13.0's two games (Phase 1 and 2)
# Needs tools/build-sdl2.sh first. ONLY="sdl2-mixer sdl2-net freedoom".
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build}"
export MLIBC_ROOT="${MLIBC_ROOT:-$BUILD_DIR/mlibc-root}"
WORK_DIR="${WORK_DIR:-$HOME/games-port}"
PORT="$ROOT/tools/games-port"
CC="$ROOT/tools/ladybird-port/instantos-cc"
JOBS="${JOBS:-$(nproc)}"
ONLY="${ONLY:-sdl2-mixer sdl2-net freedoom opentyrian scummvm mgba}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
export PKG_CONFIG_LIBDIR="$MLIBC_ROOT/lib/pkgconfig" PKG_CONFIG_SYSROOT_DIR=""

[ -f "$MLIBC_ROOT/include/SDL2/SDL.h" ] || { echo "SDL2 missing from the sysroot: run tools/build-sdl2.sh" >&2; exit 2; }

MIXER_VERSION=2.8.2  MIXER_SHA256=938dff531d00ace2296557a6599abe6f34599e2f34f0a4a08a397e2ccac8b8f7
NET_VERSION=2.4.0    NET_SHA256=9cbca2527feb3f1a622d48ba65cc7dee9b1e3f2c55ceafb7d7720bb058aafb30
CHOCO_VERSION=3.1.1  CHOCO_SHA256=1edcc41254bdc194beb0d33e267fae306556c4d24110a1d3d3f865717f25da23
FREEDOOM_VERSION=0.13.0 FREEDOOM_SHA256=3f9b264f3e3ce503b4fb7f6bdcb1f419d93c7b546f4df3e874dd878db9688f59
TYRIAN_VERSION=2.1.20260913 TYRIAN_SHA256=dbcd96383d4fa571137242c36bd7eca054cf5a08a9bf2eec15ef230d6e60680d
TYRIAN_DATA_SHA256=7790d09a2a3addcd33c66ef063d5900eb81cc9c342f4807eb8356364dd1d9277
SCUMMVM_VERSION=2026.4.0 SCUMMVM_SHA256=cd660b34104da7f85ed0a11b7c6c2320c629bb87ee297935711ebc1e09731f12
BASS_SHA256=53209b9400eab6fd7fa71518b2f357c8de75cfeaa5ba57024575ab79cc974593
MGBA_VERSION=0.10.5 MGBA_SHA256=91d6fbd32abcbdf030d58d3f562de25ebbc9d56040d513ff8e5c19bee9dacf14

mkdir -p "$WORK_DIR"
fetch() { # URL FILE SHA256
  [ -s "$WORK_DIR/$2" ] || { printf 'fetching %s\n' "$1"; curl -fsSL "$1" -o "$WORK_DIR/$2"; }
  echo "$3  $WORK_DIR/$2" | sha256sum -c --quiet - || { echo "$2 does not have the pinned checksum" >&2; exit 1; }
}
unpack() { rm -rf "$WORK_DIR/$2"; tar -C "$WORK_DIR" -xf "$WORK_DIR/$1"; }
cmake_build() { # SRC BUILD STAGE ARGS...: configure, build, install under STAGE/usr
  local s=$1 b=$2 st=$3; shift 3
  rm -rf "$b" "$st"
  cmake -S "$s" -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/tools/ladybird-port/toolchain.cmake" "$@" > "$b.configure.log" 2>&1 ||
    { tail -30 "$b.configure.log"; exit 1; }
  cmake --build "$b" -j"$JOBS"
  DESTDIR="$st" cmake --install "$b" > /dev/null 2>&1 || true
}
to_sysroot() { # STAGE: its usr/include and usr/lib into the sysroot
  cp -a "$1/usr/include/." "$MLIBC_ROOT/include/"
  cp -a "$1/usr/lib/"*.so* "$MLIBC_ROOT/lib/"
  if [ -d "$1/usr/lib/pkgconfig" ]; then
    for pc in "$1/usr/lib/pkgconfig/"*.pc; do
      sed "s|^prefix=.*|prefix=$MLIBC_ROOT|" "$pc" > "$MLIBC_ROOT/lib/pkgconfig/$(basename "$pc")"
    done
  fi
  [ ! -d "$1/usr/lib/cmake" ] || cp -a "$1/usr/lib/cmake/." "$MLIBC_ROOT/lib/cmake/"
}
lib_item() { # NAME STAGE: a package of the library, its headers and pkg-config file
  local files="$BUILD_DIR/$1/item/files"
  rm -rf "$BUILD_DIR/$1/item"; mkdir -p "$files/lib" "$files/include"
  cp -a "$2/usr/lib/"*.so* "$files/lib/"
  [ ! -d "$2/usr/lib/pkgconfig" ] || cp -a "$2/usr/lib/pkgconfig" "$files/lib/"
  [ ! -d "$2/usr/lib/cmake" ] || cp -a "$2/usr/lib/cmake" "$files/lib/"
  cp -a "$2/usr/include/." "$files/include/"
  find "$files" -type d -exec chmod 755 {} +; find "$files" -type f -exec chmod 644 {} +
  find "$files/lib" -name '*.so.*' -type f -exec llvm-strip --strip-unneeded {} + 2>/dev/null || true
  cat > "$BUILD_DIR/$1/item/meta"
  printf '%s: %s, %s\n' "$1" "$(du -sh "$files" | cut -f1)" "$BUILD_DIR/$1/item"
}

build_sdl2_mixer() {
  fetch "https://github.com/libsdl-org/SDL_mixer/releases/download/release-$MIXER_VERSION/SDL2_mixer-$MIXER_VERSION.tar.gz" \
    "SDL2_mixer-$MIXER_VERSION.tar.gz" "$MIXER_SHA256"
  unpack "SDL2_mixer-$MIXER_VERSION.tar.gz" "SDL2_mixer-$MIXER_VERSION"
  # The codecs SDL_mixer carries itself; none that needs another library.
  cmake_build "$WORK_DIR/SDL2_mixer-$MIXER_VERSION" "$WORK_DIR/mixer-build" "$WORK_DIR/mixer-stage" \
    -DSDL2MIXER_VENDORED=OFF -DSDL2MIXER_SAMPLES=OFF -DSDL2MIXER_DEPS_SHARED=OFF \
    -DSDL2MIXER_OPUS=OFF -DSDL2MIXER_MOD=OFF -DSDL2MIXER_WAVPACK=OFF -DSDL2MIXER_GME=OFF \
    -DSDL2MIXER_MIDI_FLUIDSYNTH=OFF -DSDL2MIXER_MIDI_NATIVE=OFF -DSDL2MIXER_MIDI_TIMIDITY=ON \
    -DSDL2MIXER_VORBIS=STB -DSDL2MIXER_FLAC=ON -DSDL2MIXER_FLAC_DRFLAC=ON -DSDL2MIXER_FLAC_LIBFLAC=OFF \
    -DSDL2MIXER_MP3=ON -DSDL2MIXER_MP3_MINIMP3=ON -DSDL2MIXER_MP3_MPG123=OFF
  to_sysroot "$WORK_DIR/mixer-stage"
  lib_item sdl2-mixer "$WORK_DIR/mixer-stage" <<EOF
kind=package
name=SDL_mixer
version=$MIXER_VERSION
summary=Sound effects and music for SDL2 programs
description=SDL_mixer $MIXER_VERSION mixes sound effects and plays music for programs built on SDL2: WAV, Ogg Vorbis, FLAC, MP3 and MIDI (with Timidity patches, not included).
category=Developer tools
publisher=libsdl.org
license=zlib
depends=sdl2
icon=music
tone=blue
EOF
}

build_sdl2_net() {
  fetch "https://github.com/libsdl-org/SDL_net/releases/download/release-$NET_VERSION/SDL2_net-$NET_VERSION.tar.gz" \
    "SDL2_net-$NET_VERSION.tar.gz" "$NET_SHA256"
  unpack "SDL2_net-$NET_VERSION.tar.gz" "SDL2_net-$NET_VERSION"
  cmake_build "$WORK_DIR/SDL2_net-$NET_VERSION" "$WORK_DIR/net-build" "$WORK_DIR/net-stage" -DSDL2NET_SAMPLES=OFF
  to_sysroot "$WORK_DIR/net-stage"
  lib_item sdl2-net "$WORK_DIR/net-stage" <<EOF
kind=package
name=SDL_net
version=$NET_VERSION
summary=Simple TCP and UDP networking for SDL2 programs
description=SDL_net $NET_VERSION is a small portable networking library for programs built on SDL2: TCP connections, UDP packets and name lookups.
category=Developer tools
publisher=libsdl.org
license=zlib
depends=sdl2
icon=globe
tone=blue
EOF
}

build_freedoom() {
  fetch "https://github.com/chocolate-doom/chocolate-doom/archive/refs/tags/chocolate-doom-$CHOCO_VERSION.tar.gz" \
    "chocolate-doom-$CHOCO_VERSION.tar.gz" "$CHOCO_SHA256"
  fetch "https://github.com/freedoom/freedoom/releases/download/v$FREEDOOM_VERSION/freedoom-$FREEDOOM_VERSION.zip" \
    "freedoom-$FREEDOOM_VERSION.zip" "$FREEDOOM_SHA256"
  unpack "chocolate-doom-$CHOCO_VERSION.tar.gz" "chocolate-doom-chocolate-doom-$CHOCO_VERSION"
  local src="$WORK_DIR/chocolate-doom-chocolate-doom-$CHOCO_VERSION"
  cmake_build "$src" "$WORK_DIR/choco-build" "$WORK_DIR/choco-stage" \
    -DENABLE_SDL2_NET=ON -DENABLE_SDL2_MIXER=ON -DCMAKE_DISABLE_FIND_PACKAGE_SampleRate=ON \
    -DCMAKE_DISABLE_FIND_PACKAGE_PNG=ON -DCMAKE_DISABLE_FIND_PACKAGE_FluidSynth=ON
  rm -rf "$WORK_DIR/freedoom-$FREEDOOM_VERSION"; (cd "$WORK_DIR" && unzip -q -o "freedoom-$FREEDOOM_VERSION.zip")

  local item="$BUILD_DIR/freedoom/item" bundle stuff
  bundle="$item/files/Freedoom"; stuff="$bundle/stuff"
  rm -rf "$item"; mkdir -p "$stuff/bin" "$stuff/share/doom" "$stuff/share/doc"
  cp "$PORT/freedoom/app.json" "$bundle/app.json"
  cp "$ROOT/assets/icons/gamepad.svg" "$bundle/freedoom.svg"
  "$CC" -O2 -o "$bundle/freedoom.app" "$ROOT/outside/iUserApps/bundle-launcher/launcher.c"
  install -m 755 "$WORK_DIR/choco-build/src/chocolate-doom" "$stuff/bin/chocolate-doom"
  install -m 755 "$WORK_DIR/choco-build/src/chocolate-setup" "$stuff/bin/chocolate-setup" 2>/dev/null || true
  install -m 755 "$PORT/freedoom/freedoom" "$stuff/bin/freedoom"
  cp "$WORK_DIR/freedoom-$FREEDOOM_VERSION/freedoom1.wad" "$WORK_DIR/freedoom-$FREEDOOM_VERSION/freedoom2.wad" "$stuff/share/doom/"
  cp "$WORK_DIR/freedoom-$FREEDOOM_VERSION/COPYING.txt" "$stuff/share/doc/FREEDOOM-COPYING.txt"
  cp "$src/COPYING.md" "$stuff/share/doc/CHOCOLATE-DOOM-COPYING.md"
  llvm-strip --strip-unneeded "$bundle/freedoom.app" "$stuff/bin/chocolate-doom" "$stuff/bin/chocolate-setup" 2>/dev/null || true
  cat > "$item/meta" <<EOF
kind=app
name=Freedoom
version=$FREEDOOM_VERSION-$CHOCO_VERSION
summary=The free first-person shooter, on Chocolate Doom
description=Freedoom $FREEDOOM_VERSION: two complete games of free levels, art, sound and music (Phase 1, and Phase 2, the default) played with Chocolate Doom $CHOCO_VERSION, which plays exactly as the original engine did. Music through the built-in OPL synthesizer. Arrow keys move, Ctrl fires, Space opens doors, Escape is the menu; freedoom --phase1 starts the first game.
category=Games
publisher=Freedoom project, Chocolate Doom authors
license=BSD 3-Clause (Freedoom), GPL 2 (Chocolate Doom)
depends=sdl2,sdl2-mixer,sdl2-net
icon=gamepad
tone=red
EOF
  find "$item" -type d -exec chmod 755 {} +
  find "$stuff/share" -type f -exec chmod 644 {} +
  chmod 644 "$bundle/app.json" "$bundle/freedoom.svg"
  printf 'freedoom: %s, %s\n' "$(du -sh "$item/files" | cut -f1)" "$item"
}

build_opentyrian() {
  fetch "https://github.com/opentyrian/opentyrian/archive/refs/tags/v$TYRIAN_VERSION.tar.gz" \
    "opentyrian-$TYRIAN_VERSION.tar.gz" "$TYRIAN_SHA256"
  fetch "https://camanis.net/tyrian/tyrian21.zip" tyrian21.zip "$TYRIAN_DATA_SHA256"
  unpack "opentyrian-$TYRIAN_VERSION.tar.gz" "opentyrian-$TYRIAN_VERSION"
  local src="$WORK_DIR/opentyrian-$TYRIAN_VERSION"
  make -C "$src" -j"$JOBS" CC="$CC" PKG_CONFIG=pkg-config WITH_NETWORK=true prefix=/usr \
    CFLAGS="-O2 -g0" TYRIAN_DIR=/usr/share/games/tyrian > "$WORK_DIR/opentyrian.log" 2>&1 ||
    { tail -30 "$WORK_DIR/opentyrian.log"; exit 1; }
  rm -rf "$WORK_DIR/tyrian21"; (cd "$WORK_DIR" && unzip -q -o tyrian21.zip)

  local item="$BUILD_DIR/opentyrian/item" bundle stuff
  bundle="$item/files/OpenTyrian"; stuff="$bundle/stuff"
  rm -rf "$item"; mkdir -p "$stuff/bin" "$stuff/share/tyrian" "$stuff/share/doc"
  cp "$PORT/opentyrian/app.json" "$bundle/app.json"
  cp "$ROOT/assets/icons/gamepad.svg" "$bundle/opentyrian.svg"
  "$CC" -O2 -o "$bundle/opentyrian.app" "$ROOT/outside/iUserApps/bundle-launcher/launcher.c"
  install -m 755 "$src/opentyrian" "$stuff/bin/opentyrian-bin"
  install -m 755 "$PORT/opentyrian/opentyrian" "$stuff/bin/opentyrian"
  cp "$WORK_DIR/tyrian21/"* "$stuff/share/tyrian/"
  rm -f "$stuff/share/tyrian/"*.exe "$stuff/share/tyrian/"*.EXE "$stuff/share/tyrian/"*.com
  cp "$src/COPYING" "$stuff/share/doc/OPENTYRIAN-COPYING"
  llvm-strip --strip-unneeded "$bundle/opentyrian.app" "$stuff/bin/opentyrian-bin"
  cat > "$item/meta" <<EOF
kind=app
name=OpenTyrian
version=$TYRIAN_VERSION
summary=The vertical-scrolling shooter Tyrian 2.1, freeware
description=OpenTyrian $TYRIAN_VERSION plays Tyrian 2.1, the 1995 arcade shoot-'em-up its authors made freeware: a full story mode over four episodes, arcade and two-player modes, the shop between levels, sound and music. Arrow keys fly, Space fires, Enter changes the rear weapon, Escape is the menu.
category=Games
publisher=The OpenTyrian developers; Tyrian by Eclipse Software
license=GPL 2 (OpenTyrian), freeware (Tyrian 2.1 data)
depends=sdl2,sdl2-net
icon=gamepad
tone=orange
EOF
  find "$item" -type d -exec chmod 755 {} +
  find "$stuff/share" -type f -exec chmod 644 {} +
  chmod 644 "$bundle/app.json" "$bundle/opentyrian.svg"
  printf 'opentyrian: %s, %s\n' "$(du -sh "$item/files" | cut -f1)" "$item"
}

build_scummvm() {
  fetch "https://downloads.scummvm.org/frs/scummvm/$SCUMMVM_VERSION/scummvm-$SCUMMVM_VERSION.tar.xz" \
    "scummvm-$SCUMMVM_VERSION.tar.xz" "$SCUMMVM_SHA256"
  fetch "https://downloads.scummvm.org/frs/extras/Beneath%20a%20Steel%20Sky/bass-cd-1.2.zip" bass-cd-1.2.zip "$BASS_SHA256"
  unpack "scummvm-$SCUMMVM_VERSION.tar.xz" "scummvm-$SCUMMVM_VERSION"
  local src="$WORK_DIR/scummvm-$SCUMMVM_VERSION" bin="$WORK_DIR/sdlcfg/bin"
  # configure asks sdl2-config; the sysroot's, through pkg-config.
  mkdir -p "$bin"
  printf '#!/bin/sh\ncase "$1" in\n--version) exec pkg-config --modversion sdl2;;\n--cflags) exec pkg-config --cflags sdl2;;\n--libs|--static-libs) exec pkg-config --libs sdl2;;\n--prefix) echo "%s";;\nesac\n' \
    "$MLIBC_ROOT" > "$bin/sdl2-config"
  chmod 755 "$bin/sdl2-config"
  cd "$src"
  # The engines of the freeware games ScummVM's site hands out, and the
  # classics people own: SCUMM (LucasArts), Sierra's AGI and SCI, AGOS,
  # Westwood's Kyrandia, Tinsel, SAGA, Gob.
  PATH="$bin:$PATH" CXX="$ROOT/tools/ladybird-port/instantos-c++" CC="$CC" \
    CXXFLAGS="-O2 -g0" AR=llvm-ar RANLIB=llvm-ranlib STRIP=llvm-strip \
    ./configure --host=x86_64-unknown-linux-musl --backend=sdl --prefix=/usr --with-sdl-prefix="$bin/.." \
      --enable-release --opengl-mode=none --disable-fluidsynth --disable-tts --disable-cloud --disable-libcurl \
      --disable-sdlnet --disable-seq-midi --disable-alsa --disable-sndio --disable-discord --disable-mt32emu --disable-taskbar --disable-updates \
      --disable-all-engines --enable-engine=sky,queen,lure,drascula,scumm,scumm-7-8,he,agi,sci,sci32,agos,agos2,kyra,lol,eob,tinsel,saga,ihnm,gob \
      > "$WORK_DIR/scummvm-configure.log" 2>&1 || { tail -40 "$WORK_DIR/scummvm-configure.log"; exit 1; }
  make -j"$JOBS" > "$WORK_DIR/scummvm-make.log" 2>&1 || { grep -m20 -B2 "error" "$WORK_DIR/scummvm-make.log"; exit 1; }
  rm -rf "$WORK_DIR/bass-cd-1.2"; (cd "$WORK_DIR" && unzip -q -o bass-cd-1.2.zip)

  local item="$BUILD_DIR/scummvm/item" bundle stuff
  bundle="$item/files/ScummVM"; stuff="$bundle/stuff"
  rm -rf "$item"; mkdir -p "$stuff/bin" "$stuff/share/scummvm" "$stuff/share/games/bass" "$stuff/share/doc"
  cp "$PORT/scummvm/app.json" "$bundle/app.json"
  cp "$ROOT/assets/icons/gamepad.svg" "$bundle/scummvm.svg"
  "$CC" -O2 -o "$bundle/scummvm.app" "$ROOT/outside/iUserApps/bundle-launcher/launcher.c"
  install -m 755 "$src/scummvm" "$stuff/bin/scummvm-bin"
  install -m 755 "$PORT/scummvm/scummvm" "$stuff/bin/scummvm"
  # the themes, fonts and engine data files it looks for in its data dir
  rm -rf "$WORK_DIR/scummvm-stage"; make install DESTDIR="$WORK_DIR/scummvm-stage" > /dev/null
  cp -a "$WORK_DIR/scummvm-stage/usr/share/scummvm/." "$stuff/share/scummvm/"
  cp "$WORK_DIR/bass-cd-1.2/"* "$stuff/share/games/bass/"
  cp "$src/COPYING" "$stuff/share/doc/SCUMMVM-COPYING"
  llvm-strip --strip-unneeded "$bundle/scummvm.app" "$stuff/bin/scummvm-bin"
  cat > "$item/meta" <<EOF
kind=app
name=ScummVM
version=$SCUMMVM_VERSION
summary=Classic point-and-click adventure games, with Beneath a Steel Sky
description=ScummVM $SCUMMVM_VERSION runs the classic adventure games of LucasArts (SCUMM), Sierra (AGI, SCI), Westwood (Kyrandia), Revolution and others from their original data files. Beneath a Steel Sky, made freeware by Revolution Software, comes with it and is already added; add your own games from its launcher.
category=Games
publisher=The ScummVM Team
license=GPL 3 (ScummVM), freeware (Beneath a Steel Sky)
depends=sdl2,libcxx
icon=gamepad
tone=green
EOF
  find "$item" -type d -exec chmod 755 {} +
  find "$stuff/share" -type f -exec chmod 644 {} +
  chmod 644 "$bundle/app.json" "$bundle/scummvm.svg"
  printf 'scummvm: %s, %s\n' "$(du -sh "$item/files" | cut -f1)" "$item"
}

build_mgba() {
  fetch "https://github.com/mgba-emu/mgba/archive/refs/tags/$MGBA_VERSION.tar.gz" "mgba-$MGBA_VERSION.tar.gz" "$MGBA_SHA256"
  unpack "mgba-$MGBA_VERSION.tar.gz" "mgba-$MGBA_VERSION"
  local src="$WORK_DIR/mgba-$MGBA_VERSION"
  # Its software front end asks for an OpenGL window and an accelerated
  # renderer, neither of which SDL has here: a plain window, any renderer.
  sed -i -e 's/SDL_WINDOW_OPENGL | (SDL_WINDOW_FULLSCREEN_DESKTOP/(SDL_WINDOW_FULLSCREEN_DESKTOP/' \
    -e 's/SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC/SDL_RENDERER_PRESENTVSYNC/' \
    "$src/src/platform/sdl/sw-sdl2.c"
  # The SDL front end drawing in software (no OpenGL yet), no Qt.
  cmake_build "$src" "$WORK_DIR/mgba-build" "$WORK_DIR/mgba-stage" \
    -DBUILD_QT=OFF -DBUILD_SDL=ON -DBUILD_GL=OFF -DBUILD_GLES2=OFF -DBUILD_GLES3=OFF -DUSE_EPOXY=OFF \
    -DBUILD_SHARED=OFF -DBUILD_STATIC=ON -DBUILD_LIBRETRO=OFF -DBUILD_PERF=OFF -DBUILD_TEST=OFF -DBUILD_SUITE=OFF \
    -DUSE_FFMPEG=OFF -DUSE_LIBZIP=OFF -DUSE_MINIZIP=OFF -DUSE_SQLITE3=OFF -DUSE_LUA=OFF -DUSE_EDITLINE=OFF \
    -DUSE_DISCORD_RPC=OFF -DUSE_ELF=OFF -DUSE_LZMA=OFF -DUSE_PNG=ON -DUSE_ZLIB=ON -DENABLE_SCRIPTING=OFF \
    -DCMAKE_DISABLE_FIND_PACKAGE_Qt5=ON -DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON -DCMAKE_C_FLAGS=-DUSE_FILE32API
  local item="$BUILD_DIR/mgba/item" bundle stuff
  bundle="$item/files/mGBA"; stuff="$bundle/stuff"
  rm -rf "$item"; mkdir -p "$stuff/bin" "$stuff/share/doc"
  cp "$PORT/mgba/app.json" "$bundle/app.json"
  cp "$ROOT/assets/icons/gamepad.svg" "$bundle/mgba.svg"
  "$CC" -O2 -o "$bundle/mgba.app" "$ROOT/outside/iUserApps/bundle-launcher/launcher.c"
  install -m 755 "$WORK_DIR/mgba-build/sdl/mgba" "$stuff/bin/mgba-bin"
  install -m 755 "$PORT/mgba/mgba" "$stuff/bin/mgba"
  cp "$src/LICENSE" "$stuff/share/doc/MGBA-LICENSE"
  llvm-strip --strip-unneeded "$bundle/mgba.app" "$stuff/bin/mgba-bin"
  cat > "$item/meta" <<EOF
kind=app
name=mGBA
version=$MGBA_VERSION
summary=Game Boy Advance, Game Boy and Game Boy Color emulator
description=mGBA $MGBA_VERSION plays Game Boy Advance, Game Boy and Game Boy Color games accurately and fast, with sound, save games and save states. Bring your own ROMs: open a .gba, .gb or .gbc file with it, or put them in your ROMs folder and it starts the newest. X is A, Z is B, Enter is Start, Backspace is Select, A and S are the shoulder buttons; F1-F9 save states, Shift with them loads.
category=Games
publisher=Vicki Pfau and the mGBA contributors
license=MPL 2.0
depends=sdl2
icon=gamepad
tone=violet
EOF
  find "$item" -type d -exec chmod 755 {} +
  chmod 644 "$bundle/app.json" "$bundle/mgba.svg" "$stuff/share/doc/"*
  # the check's own ROM (tools/games-port/mgba_check.py), not in the item
  clang --target=armv4t-none-eabi -nostdlib -fuse-ld=lld -Wl,-Ttext=0x08000000 -Wl,-e,_start \
    "$PORT/mgba/testrom.S" -o "$WORK_DIR/testrom.elf"
  llvm-objcopy -O binary "$WORK_DIR/testrom.elf" "$WORK_DIR/testrom.bin"
  python3 "$PORT/mgba/make-testrom.py" "$WORK_DIR/testrom.bin" "$BUILD_DIR/mgba/testrom.gba"
  printf 'mgba: %s, %s; test ROM %s\n' "$(du -sh "$item/files" | cut -f1)" "$item" "$BUILD_DIR/mgba/testrom.gba"
}

for n in $ONLY; do "build_${n//-/_}"; done
