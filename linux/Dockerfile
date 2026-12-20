# Build environment for the Linux release of Egg Island (see build_release.sh).
# Ubuntu 18.04 has glibc 2.27, so the binary built here runs on any distro with glibc 2.27 or newer.
# SDL2 is built from the official source release as a static library; its X11, Wayland, audio and gamepad
# backends stay loaded at run time (dlopen), so players need nothing installed beyond a normal desktop.
FROM ubuntu:18.04

ARG SDL_VERSION=2.32.10
ENV DEBIAN_FRONTEND=noninteractive LANG=C.UTF-8

RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential pkg-config ca-certificates curl file python3 librsvg2-bin \
        libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxinerama-dev libxss-dev \
        libxkbcommon-dev libwayland-dev libegl1-mesa-dev libgl1-mesa-dev libgles2-mesa-dev \
        libdrm-dev libgbm-dev libasound2-dev libpulse-dev libudev-dev libdbus-1-dev \
    && rm -rf /var/lib/apt/lists/*

# SDL2, static, into /opt/sdl2 (with its license, which the release ships)
RUN curl -fsSL -o /tmp/sdl.tar.gz \
        https://github.com/libsdl-org/SDL/releases/download/release-${SDL_VERSION}/SDL2-${SDL_VERSION}.tar.gz \
    && tar -xzf /tmp/sdl.tar.gz -C /tmp \
    && cd /tmp/SDL2-${SDL_VERSION} \
    && ./configure --prefix=/opt/sdl2 --enable-static --disable-shared --disable-rpath \
    && make -j"$(nproc)" && make install \
    && cp LICENSE.txt /opt/sdl2/LICENSE.txt \
    && cd / && rm -rf /tmp/sdl.tar.gz /tmp/SDL2-${SDL_VERSION}

# appimagetool and the AppImage runtime (official AppImage releases); extracted, so no FUSE is needed
RUN curl -fsSL -o /tmp/appimagetool \
        https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage \
    && chmod +x /tmp/appimagetool && cd /opt && /tmp/appimagetool --appimage-extract >/dev/null \
    && mv /opt/squashfs-root /opt/appimagetool && chmod -R a+rX /opt/appimagetool && ln -s /opt/appimagetool/AppRun /usr/local/bin/appimagetool \
    && curl -fsSL -o /opt/appimage-runtime-x86_64 \
        https://github.com/AppImage/type2-runtime/releases/download/continuous/runtime-x86_64 \
    && chmod a+r /opt/appimage-runtime-x86_64 && rm /tmp/appimagetool
ENV APPIMAGE_RUNTIME_FILE=/opt/appimage-runtime-x86_64

WORKDIR /src
