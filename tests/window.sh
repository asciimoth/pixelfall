#!/usr/bin/env bash
set -euo pipefail

export SDL_VIDEO_DRIVER=x11
export VK_DRIVER_FILES="${LAVAPIPE_ICD:?Enter nix develop first}"
export VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation
export MESA_SHADER_CACHE_DISABLE=true
test -r "$VK_LAYER_PATH/VkLayer_khronos_validation.json"

log=build/window.log
"$1" >"$log" 2>&1 &
pid=$!
trap 'kill "$pid" 2>/dev/null || true; cat "$log"' EXIT
window=$(timeout 10s xdotool search --sync --onlyvisible --name '^Pixelfall$')

# Wait for sand below the neck, with the dark background and coral top rail visible.
presented=false
for _ in {1..50}; do
    kill -0 "$pid"
    magick import -window "$window" build/window.png
    if [[ $(magick build/window.png -format '%[fx:
        p{10,10}.r < 0.15 && p{480,66}.r > 0.8 && p{480,66}.b < 0.5 &&
        p{483,330}.r > 0.9 && p{483,330}.g > 0.6
    ]' info:) == 1 ]]; then
        presented=true
        break
    fi
    sleep 0.1
done
if [[ $presented != true ]]; then
    echo "Expected the hourglass in build/window.png" >&2
    exit 1
fi
xdotool windowfocus "$window" key Escape
wait "$pid"
grep -q 'Vulkan device:' "$log"
if grep -E 'Validation Error|VUID-|ERROR / SPEC' "$log"; then
    exit 1
fi
