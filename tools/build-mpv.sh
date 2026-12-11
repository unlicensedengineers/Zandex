#!/usr/bin/env bash
# Builds mpv 0.42.0 for Zandex as the Store item "mpv" (the bundle /Apps/mpv):
# video through SDL2 (the zandex video driver: a compositor window) and sound
# through SDL2's audio (audio-manager), no OpenGL or Vulkan yet. Everything it
# needs besides SDL2 and libc++ is linked in statically:
#   FFmpeg 9.0.2 (the source of tools/build-ffmpeg.sh): every native decoder,
#     demuxer, parser and filter, network protocols with OpenSSL; no encoders
#     (the system FFmpeg in /lib/mlibc is a small one for Ladybird and screenrec)
#   libplacebo 7.387.0 (no GPU APIs: mpv uses it for its colour maths and the
#     software scaler paths), libass 0.17.5 with FreeType 2.14.3, FriBidi 1.0.18
#     and HarfBuzz 15.2.0 (no fontconfig: fonts come from /System/Assets/fonts)
#   Lua 5.2.4, for mpv's on-screen controller (the seek bar) and its scripts.
#
#   tools/build-mpv.sh        (Linux; JOBS=N; MPV_WORK=~/mpv-port)
# Out: build/mpv/item (meta, files/mpv/...). Check: tools/run-mpv-check.sh.
# Needs tools/build-mlibc.sh, tools/build-sdl2.sh, tools/build-openssl.sh,
# tools/build-zlib.sh; host: meson, ninja, nasm, python3, git.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export MLIBC_ROOT="${MLIBC_ROOT:-$ROOT/build/mlibc-root}"
export PATH="/usr/lib/llvm-20/bin:$PATH"
WORK="${MPV_WORK:-$HOME/mpv-port}"
JOBS="${JOBS:-$(nproc)}"
CC="$ROOT/tools/ladybird-port/instantos-cc"
CXX="$ROOT/tools/ladybird-port/instantos-c++"
DEPS="$WORK/deps"          # the static libraries, headers and .pc files
OUT="$ROOT/build/mpv"

MPV_VERSION=0.42.0
MPV_SHA256=bcfebbfa2b65a6d88dc97ea18117831072373e38b5785a2afb874ed4df5070dd
PLACEBO_TAG=v7.387.0
PLACEBO_COMMIT=275f7dea27924cdd34ab2e6c20e448b6bc4fab65
LIBASS_VERSION=0.17.5
LIBASS_SHA256=2dca25c0e0c837ddf00b52011b3f82cac1e4ddd3ad018227806b0c2288864acc
FREETYPE_VERSION=2.14.3
FREETYPE_SHA256=36bc4f1cc413335368ee656c42afca65c5a3987e8768cc28cf11ba775e785a5f
FRIBIDI_VERSION=1.0.18
FRIBIDI_SHA256=1de5e8073d035388b71d0b2d452b1da1f8caeea8a7702997b401fe1b6250727f
HARFBUZZ_VERSION=15.2.0
HARFBUZZ_SHA256=e2ec49090744383cdbe7df808c1cedaafba06a97be8dc4211fe546ba585f12cb
LUA_VERSION=5.2.4
LUA_SHA256=b9e2e4aad6789b3b63a056d442f7b39f0ecfca3ae0f1fc0ae4e9614401b69f4b
FFMPEG_VERSION=9.0.2
FFMPEG_SHA512=21bf3fbcdfd2f41ea6edeab40433fecfe362b09ecaa177a652471b54f9357011b4f74dab18245ab1c26f1a473b94205490baecb42289afd2effd603cd0b22b59

[ -f "$MLIBC_ROOT/lib/libc.so" ] || { echo "missing mlibc; run tools/build-mlibc.sh" >&2; exit 2; }
[ -f "$MLIBC_ROOT/lib/pkgconfig/sdl2.pc" ] || { echo "missing SDL2; run tools/build-sdl2.sh" >&2; exit 2; }
[ -f "$MLIBC_ROOT/lib/pkgconfig/openssl.pc" ] || { echo "missing OpenSSL; run tools/build-openssl.sh" >&2; exit 2; }
for t in meson ninja nasm git python3; do command -v $t > /dev/null || { echo "$t is needed" >&2; exit 2; }; done
mkdir -p "$WORK" "$DEPS"

fetch() { # URL FILE SHA256 [sha512]
  [ -s "$WORK/$2" ] || { printf 'fetching %s\n' "$1"; curl -fsSL "$1" -o "$WORK/$2"; }
  echo "$3  $WORK/$2" | sha${4:-256}sum -c --quiet - || { echo "$2 does not have the pinned checksum" >&2; exit 1; }
}
unpack() { rm -rf "$WORK/$2"; tar -C "$WORK" -xf "$WORK/$1"; }

export PKG_CONFIG_LIBDIR="$DEPS/lib/pkgconfig:$MLIBC_ROOT/lib/pkgconfig" PKG_CONFIG_PATH=
CROSS="$WORK/cross.ini"
cat > "$CROSS" <<EOF
[binaries]
c = '$CC'
cpp = '$CXX'
ar = 'llvm-ar'
strip = 'llvm-strip'
nasm = 'nasm'
pkg-config = 'pkg-config'

[properties]
needs_exe_wrapper = true

[host_machine]
system = 'linux'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'
EOF
meson_static() { # SRC BUILD ARGS...: a static library into DEPS
  local s=$1 b=$2; shift 2
  rm -rf "$b"
  meson setup "$b" "$s" --cross-file "$CROSS" --prefix "$DEPS" --libdir lib --buildtype release \
    --default-library static -Db_staticpic=true "$@" > "$b.log" 2>&1 || { tail -40 "$b.log"; exit 1; }
  ninja -C "$b" -j"$JOBS" install >> "$b.log" 2>&1 || { grep -m20 -B3 "error" "$b.log"; exit 1; }
}

# --- FreeType, FriBidi, HarfBuzz, libass ---
fetch "https://download.savannah.gnu.org/releases/freetype/freetype-$FREETYPE_VERSION.tar.xz" \
  "freetype-$FREETYPE_VERSION.tar.xz" "$FREETYPE_SHA256"
unpack "freetype-$FREETYPE_VERSION.tar.xz" "freetype-$FREETYPE_VERSION"
meson_static "$WORK/freetype-$FREETYPE_VERSION" "$WORK/b-freetype" \
  -Dharfbuzz=disabled -Dpng=disabled -Dzlib=disabled -Dbzip2=disabled -Dbrotli=disabled -Dtests=disabled

fetch "https://github.com/fribidi/fribidi/releases/download/v$FRIBIDI_VERSION/fribidi-$FRIBIDI_VERSION.tar.xz" \
  "fribidi-$FRIBIDI_VERSION.tar.xz" "$FRIBIDI_SHA256"
unpack "fribidi-$FRIBIDI_VERSION.tar.xz" "fribidi-$FRIBIDI_VERSION"
meson_static "$WORK/fribidi-$FRIBIDI_VERSION" "$WORK/b-fribidi" -Ddocs=false -Dtests=false -Dbin=false

fetch "https://github.com/harfbuzz/harfbuzz/releases/download/$HARFBUZZ_VERSION/harfbuzz-$HARFBUZZ_VERSION.tar.xz" \
  "harfbuzz-$HARFBUZZ_VERSION.tar.xz" "$HARFBUZZ_SHA256"
unpack "harfbuzz-$HARFBUZZ_VERSION.tar.xz" "harfbuzz-$HARFBUZZ_VERSION"
meson_static "$WORK/harfbuzz-$HARFBUZZ_VERSION" "$WORK/b-harfbuzz" -Dfreetype=enabled -Dglib=disabled \
  -Dgobject=disabled -Dcairo=disabled -Dicu=disabled -Dtests=disabled -Ddocs=disabled -Dutilities=disabled \
  -Dintrospection=disabled -Dbenchmark=disabled

fetch "https://github.com/libass/libass/releases/download/$LIBASS_VERSION/libass-$LIBASS_VERSION.tar.xz" \
  "libass-$LIBASS_VERSION.tar.xz" "$LIBASS_SHA256"
unpack "libass-$LIBASS_VERSION.tar.xz" "libass-$LIBASS_VERSION"
( cd "$WORK/libass-$LIBASS_VERSION" && CC="$CC" ./configure --host=x86_64-unknown-linux-musl --prefix="$DEPS" \
    --disable-shared --enable-static --with-pic --disable-fontconfig --disable-require-system-font-provider \
    > "$WORK/libass.log" 2>&1 && make -j"$JOBS" install >> "$WORK/libass.log" 2>&1 ) ||
  { tail -40 "$WORK/libass.log"; exit 1; }

# --- Lua 5.2 (mpv takes 5.1, 5.2 or LuaJIT) ---
fetch "https://www.lua.org/ftp/lua-$LUA_VERSION.tar.gz" "lua-$LUA_VERSION.tar.gz" "$LUA_SHA256"
unpack "lua-$LUA_VERSION.tar.gz" "lua-$LUA_VERSION"
make -C "$WORK/lua-$LUA_VERSION/src" -j"$JOBS" liblua.a CC="$CC" AR="llvm-ar rcu" RANLIB=llvm-ranlib \
  MYCFLAGS="-fPIC -DLUA_USE_POSIX -DLUA_USE_DLOPEN" > "$WORK/lua.log" 2>&1 || { tail -30 "$WORK/lua.log"; exit 1; }
mkdir -p "$DEPS/include/lua5.2" "$DEPS/lib/pkgconfig"
cp "$WORK/lua-$LUA_VERSION/src/"{lua.h,luaconf.h,lualib.h,lauxlib.h,lua.hpp} "$DEPS/include/lua5.2/"
cp "$WORK/lua-$LUA_VERSION/src/liblua.a" "$DEPS/lib/liblua5.2.a"
cat > "$DEPS/lib/pkgconfig/lua5.2.pc" <<EOF
prefix=$DEPS
Name: Lua
Description: Lua $LUA_VERSION
Version: $LUA_VERSION
Libs: -L\${prefix}/lib -llua5.2 -lm
Cflags: -I\${prefix}/include/lua5.2
EOF

# --- libplacebo (git: its 3rdparty submodules are not in the release archive) ---
if [ "$(git -C "$WORK/libplacebo" rev-parse HEAD 2>/dev/null)" != "$PLACEBO_COMMIT" ]; then
  rm -rf "$WORK/libplacebo"
  git clone -q --depth 1 --branch "$PLACEBO_TAG" --recurse-submodules --shallow-submodules \
    https://github.com/haasn/libplacebo.git "$WORK/libplacebo"
  [ "$(git -C "$WORK/libplacebo" rev-parse HEAD)" = "$PLACEBO_COMMIT" ] || { echo "libplacebo $PLACEBO_TAG is not the pinned commit" >&2; exit 1; }
fi
# Our libc++ declares the floating-point std::from_chars/to_chars but its library lacks them
# (__from_chars_floating_point): parse floats with the bundled fast_float instead.
sed -i 's/if constexpr (has_std_from_chars<T>) {/if constexpr (has_std_from_chars<T> \&\& !std::is_floating_point_v<T>) {/' \
  "$WORK/libplacebo/src/convert.cc"
grep -q 'is_floating_point_v<T>) {' "$WORK/libplacebo/src/convert.cc" || { echo "libplacebo from_chars patch failed" >&2; exit 1; }
meson_static "$WORK/libplacebo" "$WORK/b-placebo" -Dvulkan=disabled -Dopengl=disabled -Dd3d11=disabled \
  -Dglslang=disabled -Dshaderc=disabled -Dlcms=disabled -Ddovi=disabled -Dlibdovi=disabled \
  -Ddemos=false -Dtests=false -Dbench=false -Dfuzz=false -Dunwind=disabled -Dxxhash=disabled \
  -Dc_args="-include $ROOT/tools/mpv-port/j1.h" -Dcpp_args="-fno-exceptions -fno-rtti -DHAS_STD_TO_CHARS_FP=0"

# --- FFmpeg, static ---
FFSRC="$WORK/FFmpeg-n$FFMPEG_VERSION"
if [ ! -d "$FFSRC" ]; then
  fetch "https://github.com/FFmpeg/FFmpeg/archive/n$FFMPEG_VERSION.tar.gz" "ffmpeg-$FFMPEG_VERSION.tar.gz" "$FFMPEG_SHA512" 512
  mkdir -p "$FFSRC.tmp"; tar -C "$FFSRC.tmp" --strip-components=1 -xzf "$WORK/ffmpeg-$FFMPEG_VERSION.tar.gz"
  for p in "$ROOT"/tools/ffmpeg-port/*.patch; do patch -d "$FFSRC.tmp" -p1 --quiet < "$p"; done
  mv "$FFSRC.tmp" "$FFSRC"
fi
rm -rf "$WORK/b-ffmpeg"; mkdir -p "$WORK/b-ffmpeg"
( cd "$WORK/b-ffmpeg" && "$FFSRC/configure" --prefix="$DEPS" --enable-cross-compile --target-os=linux --arch=x86_64 \
    --cc="$CC" --cxx="$CXX" --ld="$CC" --nm=llvm-nm --ar=llvm-ar --ranlib=llvm-ranlib --strip=llvm-strip \
    --pkg-config=pkg-config --pkg-config-flags=--static --host-cc=cc --x86asmexe=nasm \
    --enable-static --disable-shared --enable-pic --disable-doc --disable-debug --disable-programs \
    --disable-autodetect --enable-zlib --enable-openssl --enable-network --enable-version3 \
    --disable-encoders --disable-muxers --disable-devices --disable-indevs --disable-outdevs \
    --disable-hwaccels --disable-vulkan --extra-cflags=-O2 > "$WORK/ffmpeg-configure.log" 2>&1 ) ||
  { tail -30 "$WORK/ffmpeg-configure.log"; exit 1; }
make -C "$WORK/b-ffmpeg" -j"$JOBS" install > "$WORK/ffmpeg-build.log" 2>&1 || { tail -40 "$WORK/ffmpeg-build.log"; exit 1; }

# --- mpv ---
fetch "https://github.com/mpv-player/mpv/archive/refs/tags/v$MPV_VERSION.tar.gz" "mpv-$MPV_VERSION.tar.gz" "$MPV_SHA256"
unpack "mpv-$MPV_VERSION.tar.gz" "mpv-$MPV_VERSION"
rm -rf "$WORK/b-mpv"
meson setup "$WORK/b-mpv" "$WORK/mpv-$MPV_VERSION" --cross-file "$CROSS" --prefix /usr --buildtype release \
  --prefer-static --auto-features=disabled -Dgl=disabled -Dvulkan=disabled -Dcplayer=true -Dlibmpv=false -Dtests=false -Dbuild-date=false -Dc_args="-include $ROOT/tools/mpv-port/j1.h" \
  -Dsdl2-video=enabled -Dsdl2-audio=enabled -Dzlib=enabled -Dlua=enabled -Diconv=disabled \
  -Dmanpage-build=disabled -Dhtml-build=disabled -Dpdf-build=disabled > "$WORK/mpv.log" 2>&1 ||
  { tail -40 "$WORK/mpv.log"; exit 1; }
ninja -C "$WORK/b-mpv" -j"$JOBS" >> "$WORK/mpv.log" 2>&1 || { grep -m20 -B3 "error" "$WORK/mpv.log"; exit 1; }

# --- the item ---
item="$OUT/item"; bundle="$item/files/mpv"; stuff="$bundle/stuff"
rm -rf "$item"; mkdir -p "$stuff/bin" "$stuff/share/doc"
cp "$ROOT/tools/mpv-port/app.json" "$bundle/app.json"
cp "$ROOT/assets/icons/play.svg" "$bundle/mpv.svg"
"$CC" -O2 -o "$bundle/mpv.app" "$ROOT/outside/iUserApps/bundle-launcher/launcher.c"
llvm-strip --strip-unneeded -o "$stuff/bin/mpv-bin" "$WORK/b-mpv/mpv"
install -m 755 "$ROOT/tools/mpv-port/mpv" "$stuff/bin/mpv"
cp "$WORK/mpv-$MPV_VERSION/LICENSE.GPL" "$stuff/share/doc/MPV-LICENSE.GPL"
cp "$WORK/mpv-$MPV_VERSION/Copyright" "$stuff/share/doc/MPV-Copyright"
llvm-strip --strip-unneeded "$bundle/mpv.app"
find "$item/files" -type d -exec chmod 755 {} +
cat > "$item/meta" <<EOF
kind=app
name=mpv
version=$MPV_VERSION
summary=A media player for video and music files and streams
description=mpv $MPV_VERSION plays almost any video or audio file (H.264, H.265, VP8, VP9, MPEG-2/4, Theora, AAC, MP3, Opus, Vorbis, FLAC and more, in MKV, MP4, WebM, Ogg, AVI ...) and http(s) streams, with subtitles and an on-screen controller. Open a file from Files or run mpv FILE in the terminal; Space pauses, the arrows seek, q quits.
category=Multimedia
publisher=The mpv developers
license=GPL 3 (mpv with FFmpeg 9.0.2, libplacebo, libass, FreeType, FriBidi, HarfBuzz, Lua)
depends=sdl2
icon=music
EOF
printf 'mpv: %s, %s\n' "$(du -sh "$item/files" | cut -f1)" "$item"
