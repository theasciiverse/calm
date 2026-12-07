#!/bin/sh
# Builds Calm as ./calm (./calm.exe on Windows), the recipe of XaoS's
# asciiverse/build.sh cut down to what Calm needs. Everything is built from
# source into av-build/ and linked in statically, so one script serves
# every target:
#   - zlib, for PNG images and notcurses' Kitty graphics
#   - ncurses 6.5 with terminal descriptions built in (xterm-256color, tmux,
#     screen and others), so it starts even where no terminfo is installed
#   - libunistring and notcurses-core, compiled from its sources with
#     asciiverse/include/notcurses/ in place of its CMake (no multimedia)
# Calm's own sources need nothing else: its help and its places are
# compiled into the binary (src/help.inc and src/places.inc, made here).
#
#   docker run --rm -v "$PWD":/src -w /src alpine:3.22 sh asciiverse/build.sh
#       Linux: static musl, needs nothing on the system
#   CC_ARCH=arm64 sh asciiverse/build.sh     (or x86_64)
#       macOS, on the runner
#   sh asciiverse/build.sh                   in an MSYS2 UCRT64 or CLANGARM64 shell
#       Windows, as ./calm.exe, on MSYS2's static zlib, ncurses,
#       libunistring and libiconv (.github/workflows/release.yml installs
#       them); notcurses-core is still ours, built below.
set -eu
ZLIB=1.3.2
NCURSES=6.5
NCURSES_SHA256=136d91bc269a9a5785e5f9e980bc76ab57428f604ce3e5a5a90cebc767971cc6
LIBUNISTRING=1.3
LIBUNISTRING_SHA256=8ea8ccf86c09dd801c8cac19878e804e54f707cf69884371130d20bde68386b7
NOTCURSES=3.0.18
NOTCURSES_COMMIT=9a508f418cd4f45327acb8e2a5fdc4708476f24b
# built into ncurses, for when the system has no terminfo entry for $TERM
FALLBACKS=xterm-256color,xterm,xterm-direct,tmux-256color,tmux,screen-256color,screen,linux,vt100,alacritty,foot,wezterm,vte-256color,konsole-256color,st-256color,ms-terminal
# where ncurses looks for terminfo: Linux distributions, macOS, Homebrew
TERMINFO_DIRS_BUILTIN=/etc/terminfo:/usr/share/terminfo:/lib/terminfo:/usr/lib/terminfo:/usr/local/share/terminfo:/opt/homebrew/share/terminfo

windows=""
case "${MSYSTEM:-}" in UCRT64|MINGW64|CLANG64|CLANGARM64) windows=1 ;; esac

if [ -f /etc/alpine-release ] && [ "$(id -u)" = 0 ]; then
  apk add --no-cache build-base curl git linux-headers >/dev/null
fi

root=$(cd "$(dirname "$0")/.." && pwd)
deps="$root/av-build"
prefix="$deps/prefix"
mkdir -p "$deps" "$prefix/lib" "$prefix/include"
sha256() { if command -v sha256sum >/dev/null; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -d' ' -f1; }
# fetch NAME URL SHA256: a GNU tarball, checked, unpacked into av-build/
fetch() {
  [ -d "$deps/$1" ] && return
  curl -sfL -o "$deps/$1.tar.gz" "$2"
  [ "$(sha256 "$deps/$1.tar.gz")" = "$3" ] || { echo "$1.tar.gz: wrong sha256" >&2; exit 1; }
  tar -xzf "$deps/$1.tar.gz" -C "$deps"
}
jobs=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)
# EXTRA_CFLAGS=-g NOSTRIP=1 for a binary a debugger can read
cflags="-O2${CC_ARCH:+ -arch $CC_ARCH}${EXTRA_CFLAGS:+ $EXTRA_CFLAGS}"
host=""
if [ "$(uname)" = Darwin ]; then
  case "${CC_ARCH:-$(uname -m)}" in
    arm64) host=aarch64-apple-darwin ;;
    *) host=x86_64-apple-darwin ;;
  esac
fi

if [ -z "$windows" ]; then
if [ ! -f "$prefix/lib/libz.a" ]; then
  [ -d "$deps/zlib" ] || git clone -q --depth 1 -b "v$ZLIB" https://github.com/madler/zlib "$deps/zlib"
  (cd "$deps/zlib" && CFLAGS="$cflags" ./configure --static --prefix="$prefix" >/dev/null &&
     make -j "$jobs" >/dev/null && make install >/dev/null)
fi

# ncurses: first tic and infocmp for this machine, which turn the fallback
# terminal descriptions into C, then the library itself
if [ ! -f "$prefix/lib/libncursesw.a" ]; then
  fetch "ncurses-$NCURSES" "https://ftp.gnu.org/gnu/ncurses/ncurses-$NCURSES.tar.gz" "$NCURSES_SHA256"
  nopts="--without-shared --without-debug --without-cxx --without-cxx-binding --without-ada
    --without-manpages --without-tests --enable-widec --disable-db-install --disable-pc-files"
  mkdir -p "$deps/ncurses-host" "$deps/ncurses-target"
  # shellcheck disable=SC2086
  (cd "$deps/ncurses-host" && "$deps/ncurses-$NCURSES/configure" --prefix="$deps/ncurses-tools" \
     $nopts >/dev/null && make -j "$jobs" >/dev/null && make install >/dev/null)
  # shellcheck disable=SC2086
  (cd "$deps/ncurses-target" && CFLAGS="$cflags" "$deps/ncurses-$NCURSES/configure" \
     --prefix="$prefix" ${host:+--host=$host} $nopts --without-progs --enable-overwrite \
     --with-fallbacks="$FALLBACKS" --with-tic-path="$deps/ncurses-tools/bin/tic" \
     --with-infocmp-path="$deps/ncurses-tools/bin/infocmp" \
     --with-terminfo-dirs="$TERMINFO_DIRS_BUILTIN" --with-default-terminfo-dir=/usr/share/terminfo \
     >/dev/null && make -j "$jobs" >/dev/null && make install >/dev/null)
fi

if [ ! -f "$prefix/lib/libunistring.a" ]; then
  fetch "libunistring-$LIBUNISTRING" "https://ftp.gnu.org/gnu/libunistring/libunistring-$LIBUNISTRING.tar.gz" "$LIBUNISTRING_SHA256"
  (cd "$deps/libunistring-$LIBUNISTRING" && CFLAGS="$cflags" ./configure --disable-shared \
     --prefix="$prefix" ${host:+--host=$host} >/dev/null && make -j "$jobs" >/dev/null &&
     make install >/dev/null)
fi
fi

# notcurses-core, from the pinned release plus asciiverse/patches/
nc="$deps/notcurses"
if [ ! -d "$nc" ]; then
  git -c advice.detachedHead=false clone -q --depth 1 -b "v$NOTCURSES" https://github.com/dankamongmen/notcurses "$nc"
  [ "$(git -C "$nc" rev-parse HEAD)" = "$NOTCURSES_COMMIT" ] || { echo "notcurses: wrong commit" >&2; exit 1; }
  for p in "$root"/asciiverse/patches/notcurses-*.patch; do git -C "$nc" apply "$p"; done
fi
if [ ! -f "$prefix/lib/libnotcurses-core.a" ] || [ -n "$(find "$root/asciiverse/include/notcurses" "$root/asciiverse/patches" -newer "$prefix/lib/libnotcurses-core.a" -type f)" ]; then
  rm -rf "$deps/notcurses-obj" && mkdir -p "$deps/notcurses-obj"
  ncdefs=""
  if [ -n "$windows" ]; then
    ncdefs="-DNCURSES_STATIC -I$MINGW_PREFIX/include/ncursesw"
  elif [ "$(uname)" != Darwin ]; then
    ncdefs="-D_XOPEN_SOURCE=700 -D_GNU_SOURCE -D_DEFAULT_SOURCE"
  fi
  for f in "$nc"/src/lib/*.c "$nc"/src/compat/compat.c; do
    # shellcheck disable=SC2086
    cc $cflags -std=gnu2x -w -DNDEBUG $ncdefs -I"$root/asciiverse/include/notcurses" \
      -I"$nc/include" -I"$nc/src" -I"$prefix/include" -c "$f" \
      -o "$deps/notcurses-obj/$(basename "$f" .c).o"
  done
  rm -f "$prefix/lib/libnotcurses-core.a"
  ar rc "$prefix/lib/libnotcurses-core.a" "$deps"/notcurses-obj/*.o
  ranlib "$prefix/lib/libnotcurses-core.a"
fi

# the help and the places, as C string literals
cd "$root"
quote() { sed -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e 's/^/"/' -e 's/$/\\n"/' "$1"; }
{
  echo "/* made by asciiverse/build.sh from help/calm.hlp */"
  quote help/calm.hlp
  echo ";"
} > src/help.inc
{
  echo "/* made by asciiverse/build.sh from places/ */"
  for f in places/*.cpl; do
    printf '{"%s",\n' "$(basename "$f")"
    quote "$f"
    echo "},"
  done
} > src/places.inc

srcs="src/calm.c src/render.c src/fractals.c src/palette.c src/place.c src/png.c
  src/gui.c src/menu.c src/xshl.c src/help.c src/tui.c"
# -O3 and -ffast-math for the ray marcher: it is all floating point
calmflags="$cflags -O3 -ffast-math -fno-finite-math-only -std=gnu11"
if [ -n "$windows" ]; then
  # notcurses wants Winsock and GetUserNameEx (secur32) on Windows
  exe="$root/calm.exe"
  libs="-lnotcurses-core -lncursesw -lunistring -liconv -lz -lm -lpthread -lws2_32 -lwsock32 -lsecur32"
  static="-static" defs="-DNCURSES_STATIC"
else
  exe="$root/calm"
  libs="-lnotcurses-core -lncursesw -lunistring -lz -lm -lpthread"
  static="-static" defs=""
  [ "$(uname)" = Darwin ] && static="" libs="$libs -liconv"
fi
rm -f "$exe"
# shellcheck disable=SC2086
cc $calmflags -Wall -Wno-unused-function $defs -Isrc -I"$prefix/include" -I"$nc/include" \
  $srcs $static -L"$prefix/lib" $libs -o "$exe"
if [ -z "${NOSTRIP:-}" ]; then
  if command -v strip >/dev/null; then strip "$exe"; else llvm-strip "$exe"; fi
fi
echo "built $(basename "$exe")"
