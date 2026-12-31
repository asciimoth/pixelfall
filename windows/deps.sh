#!/usr/bin/env bash
set -euo pipefail

# Native MSYS2 builds use the same sources as the Linux flake. Cross builds
# supply the unpacked sources through Nix instead.
fetch_source() {
    local name=$1 url=$2 hash=$3
    local archive="build/win-deps/$name-$hash.tar.gz"
    if [[ ! -f $archive ]]; then
        curl --fail --location --retry 3 "$url" -o "$archive.tmp"
        echo "$hash  $archive.tmp" | sha256sum -c -
        mv "$archive.tmp" "$archive"
    fi
    echo "$hash  $archive" | sha256sum -c -
    mkdir -p "build/win-deps/$name"
    tar xzf "$archive" --strip-components=1 -C "build/win-deps/$name"
}

if [[ -z ${BOX2D_SRC:-} ]]; then
    mkdir -p build/win-deps
    fetch_source box2d \
        https://codeload.github.com/erincatto/box2d/tar.gz/178495ba35695aefe9c321e569d2277f06db3b90 \
        f226d0684c46d06ddbc947c2ab33758cb220eca6624549778250e94f845097c9
    fetch_source luautf8 https://codeload.github.com/starwing/luautf8/tar.gz/refs/tags/0.2.1 \
        ea52075cd960aed8c37512ab31cdc166aa77a6458504d29f33ae40b93d2d8594
    fetch_source lpeg https://www.inf.puc-rio.br/~roberto/lpeg/lpeg-1.1.0.tar.gz \
        4b155d67d2246c1ffa7ad7bc466c1ea899bbc40fef0257cc9c03cecbaed4352a
else
    mkdir -p build/win-deps/{box2d,luautf8,lpeg}
    cp -R "$BOX2D_SRC"/{src,include,LICENSE} build/win-deps/box2d/
    chmod -R u+w build/win-deps/box2d
    tar xzf "$LUAUTF8_SRC" --strip-components=1 -C build/win-deps/luautf8
    tar xzf "$LPEG_SRC" --strip-components=1 -C build/win-deps/lpeg
fi
patch -d build/win-deps/box2d -p1 < box2d-friction.patch
