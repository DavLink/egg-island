#!/bin/sh
# Builds the Linux release in an Ubuntu 18.04 container (glibc 2.27 baseline):
#   dist/EggIsland-X.Y.Z-linux-x64.tar.gz and dist/EggIsland-X.Y.Z-linux-x64.AppImage
# Usage: linux/build_release.sh X.Y.Z        (needs Docker; no ROM involved)
set -eu
VERSION="${1:?usage: linux/build_release.sh X.Y.Z}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
IMAGE=egg-island-linux-build
docker build -t "$IMAGE" "$ROOT/linux"
docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp -v "$ROOT:/src" "$IMAGE" \
    python3 -I build.py --release --linux --version "$VERSION" --cc gcc --sdl-prefix /opt/sdl2
