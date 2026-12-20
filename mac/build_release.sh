#!/bin/sh
# Builds the macOS download on a Mac: dist/EggIsland-X.Y.Z-macos.zip (EggIsland.app, arm64 + x86_64).
# Usage: mac/build_release.sh X.Y.Z        (needs Xcode command line tools and cmake; no ROM involved)
set -eu
VERSION="${1:?usage: mac/build_release.sh X.Y.Z}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SDL_VERSION=2.32.10
SDL_PREFIX="$ROOT/third_party/sdl2-mac"
export MACOSX_DEPLOYMENT_TARGET=10.13

if [ ! -x "$SDL_PREFIX/bin/sdl2-config" ]; then       # SDL2, universal and static, from the official tarball
    WORK="$ROOT/third_party/sdl2-mac-build"
    rm -rf "$WORK"; mkdir -p "$WORK"
    curl -fsSL -o "$WORK/sdl.tar.gz" \
        "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VERSION/SDL2-$SDL_VERSION.tar.gz"
    tar -xzf "$WORK/sdl.tar.gz" -C "$WORK"
    cmake -S "$WORK/SDL2-$SDL_VERSION" -B "$WORK/build" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" -DCMAKE_OSX_DEPLOYMENT_TARGET=10.13 \
        -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST=OFF -DCMAKE_INSTALL_PREFIX="$SDL_PREFIX"
    cmake --build "$WORK/build" --parallel
    cmake --install "$WORK/build"
    cp "$WORK/SDL2-$SDL_VERSION/LICENSE.txt" "$SDL_PREFIX/LICENSE.txt"
    rm -rf "$WORK"
fi

if [ ! -f "$ROOT/mac/egg.icns" ] && command -v rsvg-convert >/dev/null 2>&1; then   # the egg as the app icon
    SET="$ROOT/third_party/egg.iconset"
    rm -rf "$SET"; mkdir -p "$SET"
    SVG="$ROOT/egg.svg"; [ -f "$SVG" ] || SVG="$ROOT/public/egg.svg"
    for s in 16 32 128 256 512; do
        rsvg-convert -w $s -h $s -o "$SET/icon_${s}x${s}.png" "$SVG"
        rsvg-convert -w $((s*2)) -h $((s*2)) -o "$SET/icon_${s}x${s}@2x.png" "$SVG"
    done
    iconutil -c icns -o "$ROOT/mac/egg.icns" "$SET"
    rm -rf "$SET"
fi

cd "$ROOT"
python3 -I build.py --release --mac --version "$VERSION" --sdl-prefix "$SDL_PREFIX"
