#!/usr/bin/env bash
# Builds the Direct3D 8 library of the Linux port: DXVK native at the same
# pinned commit as the macOS build, without the macOS patch (Linux needs
# none of it). The result goes to build/deps/dxvk-install (or
# $MA_DEPS_DIR/dxvk-install). The script does nothing when that folder is
# current.
#
# Needs: meson ninja glslangValidator patch, and SDL3 with its development
# files (the native SDL3 window backend of DXVK is what the game draws into).
set -euo pipefail

ROOT="$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)"
DEPS="${MA_DEPS_DIR:-$ROOT/build/deps}"
URL="https://github.com/doitsujin/dxvk.git"
COMMIT="c5a1e6355114b03cea7782f9eb14abd129e218e3"

SRC="$DEPS/dxvk-src"
BLD="$DEPS/dxvk-build"
OUT="$DEPS/dxvk-install"
STAMP="$OUT/.ma-stamp"

if [ -f "$STAMP" ] && [ "$(cat "$STAMP")" = "$COMMIT" ] && ls "$OUT"/lib/libdxvk_d3d8.so >/dev/null 2>&1; then
  echo "linux_dxvk: $OUT is current"
  exit 0
fi

for tool in git meson ninja glslangValidator patch; do
  command -v "$tool" >/dev/null || { echo "linux_dxvk: $tool is missing" >&2; exit 1; }
done

rm -rf "$SRC" "$BLD" "$OUT"
mkdir -p "$SRC"
git -C "$SRC" init -q
git -C "$SRC" remote add origin "$URL"
git -C "$SRC" fetch -q --depth 1 origin "$COMMIT"
git -C "$SRC" checkout -q FETCH_HEAD
git -C "$SRC" submodule update -q --init --recursive --depth 1
patch -d "$SRC" -p1 --forward < "$ROOT/tools/dxvk-optional-storage-bits.patch"

meson setup "$BLD" "$SRC" --buildtype=release \
  -Denable_dxgi=false -Denable_d3d10=false -Denable_d3d11=false \
  -Dnative_sdl3=enabled -Dnative_sdl2=disabled -Dnative_glfw=disabled \
  -Dnative_xcb=disabled -Dnative_wayland=disabled \
  --prefix="$OUT" --libdir=lib
ninja -C "$BLD"
meson install -C "$BLD" >/dev/null

printf '%s\n' "$COMMIT" > "$STAMP"
echo "linux_dxvk: built $OUT"
