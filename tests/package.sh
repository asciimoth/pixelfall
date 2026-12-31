#!/usr/bin/env bash
# Expand the two sh -c scripts inside their containers.
# shellcheck disable=SC2016
set -euo pipefail

# Supply only the compressed archive, without the checkout or development shell.
run=(docker run --rm --init -i --network none --user nobody -e HOME=/tmp -w /tmp)
"${run[@]}" -e PIXELFALL_LOG_LEVEL=error debian:bookworm-slim sh -eu -c '
    tar xzf -
    mv pixelfall "installed game"
    dir="/tmp/installed game"
    app="$dir/pixelfall"
    if grep -alF /nix/store/ "$app" "$dir"/lib/*; then
        echo "Found a Nix store path in the Linux package" >&2
        exit 1
    fi
    test "$("$app" lookup default)" = "$dir/demos/default"
    for demo in "$dir"/demos/*/; do
        name=$(basename "$demo")
        echo "Testing $name"
        "$app" run "$name" --headless --ticks 10
    done
' < "$1"

# Exercise SDL, the embedded launcher font and Vulkan on Debian 12 Lavapipe.
image=$(docker build --quiet --load - <<'DOCKERFILE'
FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
    xvfb xauth libvulkan1 mesa-vulkan-drivers libx11-xcb1 libxcursor1 libxi6 \
    libxrandr2 libxss1 libxtst6 fontconfig-config fonts-dejavu-core xdotool && \
    rm -rf /var/lib/apt/lists/*
DOCKERFILE
)
"${run[@]}" -e SDL_VIDEO_DRIVER=x11 "$image" xvfb-run -a -s "-screen 0 1280x900x24" \
    timeout 30s sh -eu -c '
    tar xzf -
    app=/tmp/pixelfall/pixelfall
    "$app" &
    pid=$!
    id=$(timeout 10s xdotool search --sync --onlyvisible --all --pid "$pid" --name "^Pixelfall$")
    xdotool windowfocus "$id" key Escape
    wait "$pid"
    "$app" run default --direct --ticks 30 --seed 42
' < "$1"
