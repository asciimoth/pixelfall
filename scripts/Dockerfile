FROM debian:bookworm-slim AS builder
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential cmake pkg-config libenet-dev libzstd-dev libpng-dev libluajit-5.1-dev \
    libpango1.0-dev libvulkan-dev libx11-dev libxext-dev libxrandr-dev libxcursor-dev \
    libxi-dev libxfixes-dev libxss-dev libxtst-dev libx11-xcb-dev libwayland-dev \
    wayland-protocols libxkbcommon-dev libdecor-0-dev libdbus-1-dev libegl-dev && \
    rm -rf /var/lib/apt/lists/*

WORKDIR /deps
COPY deps/sdl3 sdl3
COPY scripts/sdl3-vulkan.patch .
RUN patch -F0 -d sdl3 -p1 < sdl3-vulkan.patch && \
    cmake -S sdl3 -B sdl-build -DCMAKE_BUILD_TYPE=Release -DSDL_STATIC=ON \
        -DSDL_SHARED=OFF -DSDL_TEST_LIBRARY=OFF -DSDL_DEPS_SHARED=ON && \
    cmake --build sdl-build --parallel "$(nproc)" --target install

COPY deps/box2d box2d
COPY box2d-friction.patch .
RUN patch -d box2d -p1 < box2d-friction.patch && \
    cmake -S box2d -B box-build -DCMAKE_BUILD_TYPE=Release -DBOX2D_SAMPLES=OFF \
        -DBOX2D_UNIT_TESTS=OFF -DBOX2D_DISABLE_SIMD=ON && \
    cmake --build box-build --parallel "$(nproc)" --target install

COPY deps/yyjson yyjson
RUN cmake -S yyjson -B json-build -DCMAKE_BUILD_TYPE=Release && \
    cmake --build json-build --parallel "$(nproc)" --target install

COPY deps/*.tar.gz ./
RUN mkdir luautf8 lpeg && \
    tar xzf luautf8.tar.gz --strip-components=1 -C luautf8 && \
    tar xzf lpeg.tar.gz --strip-components=1 -C lpeg && \
    cc -O2 -fPIC $(pkg-config --cflags luajit) -c luautf8/lutf8lib.c lpeg/*.c && \
    ar rcs lua-utf8.a lutf8lib.o && ar rcs lpeg.a lp*.o

WORKDIR /app
COPY Makefile .
COPY windows/build.mk windows/
COPY src src
RUN LDFLAGS='-Wl,--disable-new-dtags,-rpath,\$$ORIGIN/lib' make build VIEWER_STATIC=0 LUA_MODULE_DIR=/deps

# Collect transitive dependencies by SONAME. The system supplies glibc, its
# loader and the video drivers SDL opens at runtime.
RUN <<'EOF_LIBS'
set -eu
mkdir -p /out/lib /out/licenses
install -s build/pixelfall /out/
ldd /out/pixelfall > libraries
awk '$3 ~ /^\// {print $1, $3}' libraries | while read -r name path; do
    package=$(dpkg-query -S "*/$name" | cut -d: -f1)
    if [ "$package" = libc6 ]; then continue; fi
    cp -L "$path" "/out/lib/$name"
    cp "/usr/share/doc/$package/copyright" "/out/licenses/$package.txt"
done
cp /deps/box2d/LICENSE /out/licenses/Box2D.txt
cp /deps/sdl3/LICENSE.txt /out/licenses/SDL3.txt
cp /deps/yyjson/LICENSE /out/licenses/yyjson.txt
cp /deps/luautf8/LICENSE /out/licenses/luautf8.txt
cp /deps/lpeg/lpeg.html src/launcher/OFL.txt /out/licenses/
EOF_LIBS

FROM scratch
COPY --from=builder /out/ /
