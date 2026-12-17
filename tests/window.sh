#!/usr/bin/env bash
set -euo pipefail

export SDL_VIDEO_DRIVER=x11
export VK_DRIVER_FILES="${LAVAPIPE_ICD:?Enter nix develop first}"
export VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation
export MESA_SHADER_CACHE_DISABLE=true
test -r "$VK_LAYER_PATH/VkLayer_khronos_validation.json"

log=build/window.log
"$1" --hourglass >"$log" 2>&1 &
pid=$!
cleanup() {
    kill "$pid" 2>/dev/null || true
    if [[ -n ${late:-} ]]; then
        kill "$late" 2>/dev/null || true
        cat build/late-prop.log
    fi
    if [[ -n ${peer:-} ]]; then
        kill "$peer" 2>/dev/null || true
        cat build/join.log
    fi
    cat "$log"
}
trap cleanup EXIT
# Poll the rendered result so slower software drivers can finish presenting.
wait_for_frame() {
    local process=$1 id=$2 path=$3 condition=$4
    for _ in {1..50}; do
        kill -0 "$process"
        magick import -window "$id" "$path"
        if [[ $(magick "$path" -format "%[fx:$condition]" info:) == 1 ]]; then
            return
        fi
        sleep 0.1
    done
    echo "Expected frame did not appear in $path" >&2
    return 1
}

window=$(timeout 10s xdotool search --sync --onlyvisible --name '^Pixelfall$')
# Wait for sand below the neck, with the dark background and coral top rail visible.
wait_for_frame "$pid" "$window" build/window.png '
    p{10,10}.r < 0.15 && p{480,66}.r > 0.8 && p{480,66}.b < 0.5 &&
    p{483,330}.r > 0.9 && p{483,330}.g > 0.6'
xdotool windowfocus "$window" key Escape
wait "$pid"
grep -q 'Vulkan device:' "$log"
if grep -E 'Validation Error|VUID-|ERROR / SPEC' "$log"; then
    exit 1
fi

# Exercise real coordinate conversion, a numbered stamp and the shared room HUD.
log=build/room.log
# Keep the test independent of a running local game.
export PIXELFALL_PORT=$((20000 + RANDOM))
"$1" >"$log" 2>&1 &
pid=$!
window=$(timeout 10s xdotool search --sync --onlyvisible --name '^Pixelfall$')
xdotool windowfocus "$window"
sleep 0.4
grep -q "Listening on UDP $PIXELFALL_PORT" "$log"
# Select rock on the toolbar. Space outside the room must not stamp an edit.
xdotool mousemove --window "$window" 290 830 click 1 key space
xdotool mousemove --window "$window" 800 180 click 1
xdotool mousemove --window "$window" 640 420
wait_for_frame "$pid" "$window" build/room.png '
    p{200,260}.r > 0.8 && p{560,220}.b > 0.65 &&
    p{1174,636}.r > 0.95 && p{1174,636}.g > 0.9 && p{1216,576}.r > 0.95 &&
    p{608,168}.g > 0.9 && p{614,170}.r > 0.95 &&
    p{800,168}.b > 0.65 && p{800,168}.r > 0.52'

# The join snapshot must include the host's flight mode.
xdotool key f
wait_for_frame "$pid" "$window" build/hover.png '
    p{606,188}.g > 0.95 && p{616,188}.g > 0.95'

# Start another flagless viewer after the host edit. Check the snapshot, then
# send an edit back and compare both worlds after the host ends the session.
"$1" >build/join.log 2>&1 &
peer=$!
joined=$(timeout 10s xdotool search --sync --onlyvisible --all --pid "$peer" --name '^Pixelfall$')
xdotool windowfocus "$joined"
for _ in {1..50}; do
    kill -0 "$peer"
    if grep -q 'Joined as player 2' build/join.log; then break; fi
    sleep 0.1
done
grep -q 'Joined as player 2' build/join.log
wait_for_frame "$peer" "$joined" build/join.png '
    p{800,168}.b > 0.65 && p{800,168}.r > 0.52 &&
    p{608,168}.g > 0.9 && p{664,168}.r > 0.9 && p{670,170}.g > 0.95'

# W after a flight toggle is continuous movement, even before confirmation.
# Ascend to the ceiling and then fly down to the gate.
xdotool key f keydown w
wait_for_frame "$peer" "$joined" build/ceiling.png '
    p{664,42}.r > 0.9 && p{670,44}.g > 0.95'
xdotool keyup w keydown s
wait_for_frame "$peer" "$joined" build/flight.png '
    p{664,268}.r > 0.9 && p{670,270}.g > 0.95'
xdotool keyup s

# Dig under P2 while the pointer is elsewhere. The gate opens at the avatar.
xdotool key e
wait_for_frame "$peer" "$joined" build/dig.png '
    p{668,294}.r < 0.5 && p{610,294}.r > 0.55 && p{664,268}.r > 0.9'
xdotool key f

# A joined player can start the solver in an ordinary room. Shift changes
# the beam into a box. Check the blocked preview over water.
xdotool mousemove --window "$joined" 750 830 click 1 keydown Shift_L
# Straddle the waterline. Only the submerged part should be hatched.
xdotool mousemove --window "$joined" 1100 208
wait_for_frame "$peer" "$joined" build/blocked.png '
    p{1094,202}.r > 0.95 && p{1094,202}.g < 0.5 && p{1094,202}.b < 0.5 &&
    p{1102,210}.r > 0.72 && p{1102,210}.b < 0.6 && p{1100,204}.r < 0.5'
# With Ctrl and Shift held the same box fits. The water loses its red hatching.
xdotool keydown Control_L
wait_for_frame "$peer" "$joined" build/background-preview.png '
    p{1094,202}.r > 0.95 && p{1094,202}.b > 0.7 && p{1102,210}.r < 0.5'
xdotool keyup Control_L

# Select Box without a number shortcut. The next arrow stops on the last page.
xdotool keyup Shift_L mousemove --window "$joined" 1240 820 click --repeat 2 1
xdotool mousemove --window "$joined" 36 830 click 1
wait_for_frame "$peer" "$joined" build/palette.png '
    p{8,820}.r > 0.95 && p{8,820}.g > 0.7 && p{120,820}.r > 0.09 && p{120,820}.r < 0.2'
# Tab selects Barrel. The two hoops straddle the staves on the right ledge.
xdotool key Tab mousemove --window "$joined" 1068 640 click 1 mousemove --window "$joined" 900 600
wait_for_frame "$peer" "$joined" build/barrel.png '
    p{76,820}.r > 0.95 && p{1068,634}.b > 0.7 && p{1068,634}.b > p{1068,634}.r &&
    p{1068,640}.r > 0.8 && p{1068,640}.b < 0.4 && p{1068,646}.b > p{1068,646}.r'
# Stamp the resting barrel and the rock below it. Move off both to clear the preview.
xdotool key Tab mousemove --window "$joined" 1068 640 click 1
xdotool mousemove --window "$joined" 1068 700 click 1 mousemove --window "$joined" 900 600
wait_for_frame "$peer" "$joined" build/spray.png '
    p{190,820}.r > 0.95 && p{190,820}.b > 0.7 && p{578,830}.r > 0.9 &&
    p{1068,640}.r > 0.95 && p{1068,640}.g < 0.2 && p{1068,640}.b > 0.45 &&
    p{1068,700}.r > 0.95 && p{1068,700}.g < 0.2 && p{1068,700}.b > 0.45'
# Paint a quick stroke from the barrel down onto stone. Its release can
# arrive before a held sample. A second drag paints across the lower wall.
xdotool key Tab mousemove --window "$joined" 1068 640 mousedown 1 mousemove --window "$joined" 1068 664 mouseup 1
# Leave the room before the next held sample. Keep the last point on the wall,
# without drawing from there to the toolbar or back into the room on release.
xdotool mousemove --window "$joined" 1080 724 mousedown 1 mousemove --window "$joined" 1160 724 \
    mousemove --window "$joined" 1160 830 mousemove --window "$joined" 1160 770 mouseup 1
xdotool mousemove --window "$joined" 900 600
wait_for_frame "$peer" "$joined" build/paint.png '
    p{292,820}.g > 0.9 && p{292,820}.b > 0.85 && p{574,828}.r > 0.9 &&
    p{1068,640}.g > 0.9 && p{1068,640}.r < 0.3 && p{1068,658}.g > 0.9 &&
    p{1120,724}.g > 0.9 && p{1160,724}.g > 0.9 && p{1080,724}.g > 0.9 &&
    p{1160,770}.g < 0.5 && p{1068,700}.r > 0.95 && p{1068,700}.g < 0.2'
# Select Blood and click above the left platform. The red pool should stay
# visible after the cursor moves away.
xdotool mousemove --window "$joined" 430 830 click 1
xdotool mousemove --window "$joined" 474 486 click 1 mousemove --window "$joined" 300 410
wait_for_frame "$peer" "$joined" build/blood-brush.png '
    p{400,820}.r > 0.9 && p{400,820}.g < 0.4 && p{400,820}.b < 0.5 &&
    p{474,490}.r > 0.6 && p{474,490}.g < 0.2 && p{474,490}.b < 0.35'
# Holding the button while moving the cursor pours at the new position.
xdotool mousedown 1 mousemove --window "$joined" 246 410
wait_for_frame "$peer" "$joined" build/blood-pour.png '
    p{246,418}.r > 0.6 && p{246,418}.g < 0.2 && p{246,418}.b < 0.35'
xdotool mouseup 1
# A fir pins its base just above the right ledge without holding Ctrl.
xdotool key Tab mousemove --window "$joined" 1100 650 click 1 mousemove --window "$joined" 900 600
wait_for_frame "$peer" "$joined" build/join-fir.png '
    p{490,820}.g > 0.8 && p{1100,552}.g > p{1100,552}.r &&
    p{1100,640}.r > 0.4 && p{1100,640}.g < 0.4 && p{1100,640}.b < 0.3'
# Tab wraps to Sand, and six reverse steps select Box again.
xdotool key Tab
wait_for_frame "$peer" "$joined" build/palette-keyboard.png '
    p{8,820}.r > 0.95 && p{290,820}.r > 0.09 && p{290,820}.r < 0.2'
xdotool key shift+Tab shift+Tab shift+Tab shift+Tab shift+Tab shift+Tab
# Scroll back over the toolbar. The original page returns and Box stays active.
xdotool mousemove --window "$joined" 600 830 click 4
xdotool mousemove --window "$joined" 1120 646 click 1 mousemove --window "$joined" 1050 600
wait_for_frame "$peer" "$joined" build/join-box.png '
    p{1116,646}.r > 0.6 && p{1116,646}.g < 0.55 && p{1096,646}.r < 0.5 &&
    p{290,820}.r > 0.09 && p{290,820}.r < 0.2'
# A Ctrl-click places a dim beam. A regular beam can overlap its right end.
xdotool key 7 keydown Control_L mousemove --window "$joined" 836 486 click 1 keyup Control_L
xdotool mousemove --window "$joined" 900 486 click 1 mousemove --window "$joined" 800 400
wait_for_frame "$peer" "$joined" build/background.png '
    p{800,480}.r > 0.65 && p{800,480}.r < 0.72 &&
    p{854,480}.r > 0.95 && p{920,480}.r > 0.95'
# The right tank stays blue over the submerged beam, with the wood tint visible.
xdotool keydown Control_L mousemove --window "$joined" 1100 232 click 1 keyup Control_L
xdotool mousemove --window "$joined" 800 400
wait_for_frame "$peer" "$joined" build/background-water.png '
    p{1100,252}.r > p{1160,252}.r + 0.14 &&
    p{1100,252}.b > 0.6 && p{1100,252}.b > p{1100,252}.r + 0.18'
# Grab mode outlines the submerged beam and the edge between the two dry beams.
xdotool key 8 mousemove --window "$joined" 1100 258
wait_for_frame "$peer" "$joined" build/background-grab.png '
    p{1064,252}.r > 0.95 && p{1064,252}.b > 0.7 &&
    p{852,486}.b > 0.7 && p{850,486}.b < 0.5'
xdotool mousedown 1 mousemove --window "$joined" 1100 160
wait_for_frame "$peer" "$joined" build/background-lift.png '
    p{1070,160}.r > 0.48 && p{1070,160}.b < 0.4 && p{1100,252}.r < 0.3'
xdotool mouseup 1
xdotool mousemove --window "$joined" 1240 820 click 1 key 1

# A third player joins after the box exists, makes a cut and stays through
# the final edits. Its first confirmed action must come from live play.
"$1" --headless --demo --join 127.0.0.1 "$PIXELFALL_PORT" >build/late-prop.log 2>&1 &
late=$!
for _ in {1..50}; do
    kill -0 "$late"
    if grep -q 'Player 3 joined' "$log"; then break; fi
    sleep 0.1
done
grep -q 'Player 3 joined' "$log"

# With a 960 x 720 window the room is letterboxed. The host's rock is now
# under the stationary pointer at (600,171). Space must use the new mapping.
# The 1 shortcut also returns the toolbar to its first page with Sand selected.
xdotool mousemove --window "$joined" 600 171 windowsize --sync "$joined" 960 720
wait_for_frame "$peer" "$joined" build/resized.png '
    p{600,162}.r > 0.9 && p{600,169}.g > 0.25 && p{8,650}.r > 0.95'
xdotool key space mousemove --window "$joined" 500 200
wait_for_frame "$peer" "$joined" build/cut.png '
    p{600,169}.g < 0.25 && p{600,169}.b > 0.3'

# Exit immediately after two taps. Both must be sealed and reach the peer.
xdotool windowfocus "$window" mousemove --window "$window" 1140 210 key F3
xdotool key --delay 0 space mousedown 3 mouseup 3 key --delay 0 Escape
wait "$pid"
wait "$peer"
wait "$late"
grep -Eq 'actions=[1-9][0-9]*$' build/late-prop.log
late=
grep -q 'actions=4$' "$log"
grep -q 'actions=20$' build/join.log
trace=$(awk '/^beam / {print $2}' "$log")
test -n "$trace"
grep -Fq "beam $trace " build/join.log
grep -q '^Restored checkpoint at tick ' build/late-prop.log
result=$(awk '/^tick=/ { print $1, $2 }' "$log")
test -n "$result"
grep -Fq "$result " build/join.log
grep -Fq "$result " build/late-prop.log
if grep -E 'Validation Error|VUID-|ERROR / SPEC' "$log" build/join.log; then
    exit 1
fi

# Holding the brush takes over from the demo. Check both the initial tap
# and the rock painted after moving with the mouse button still down.
peer=
log=build/demo.log
"$1" --solo --beam --demo --ticks 240 --record build/window.pfr >"$log" 2>&1 &
pid=$!
window=$(timeout 10s xdotool search --sync --onlyvisible --name '^Pixelfall$')
xdotool windowfocus "$window" mousemove --window "$window" 800 180 key 3 mousedown 1
xdotool mousemove --window "$window" 830 180
wait_for_frame "$pid" "$window" build/demo.png '
    p{800,168}.b > 0.65 && p{800,168}.r > 0.52 &&
    p{830,174}.g > 0.25 && p{830,174}.g < 0.4'
xdotool mouseup 1
# --beam and --demo together must still allow movement and prop tools.
# Place a beam just above the right platform and lift it by its center.
xdotool key f key 7 mousemove --window "$window" 868 480 click 1
xdotool mousemove --window "$window" 880 380
wait_for_frame "$pid" "$window" build/placement.png '
    p{846,482}.r > 0.6 && p{846,482}.g < 0.55 && p{846,482}.b < 0.4 &&
    p{704,820}.r > 0.9'
# Grab mode outlines free props in the player's color, leaving grid wood alone.
xdotool key 8 mousemove --window "$window" 868 486
wait_for_frame "$pid" "$window" build/grab-ready.png '
    p{846,480}.r < 0.5 && p{846,480}.g > 0.95 && p{846,480}.b > 0.8 &&
    p{660,286}.r > 0.9 && p{660,286}.b < 0.6'
xdotool key 7 mousedown 2
xdotool mousemove --window "$window" 880 380
wait_for_frame "$pid" "$window" build/grab.png '
    p{820,820}.g > 0.8 && p{820,820}.b > 0.75 &&
    p{846,482}.b > 0.4 && p{880,380}.g > 0.9'
xdotool mousemove --window "$window" 1020 360 mouseup 2
# The boat preview shows the bottom and both sides, with room inside.
xdotool key 9 mousemove --window "$window" 1068 160
wait_for_frame "$pid" "$window" build/boat-preview.png '
    p{936,820}.r > 0.9 && p{1020,154}.g > 0.95 && p{1114,154}.g > 0.95 &&
    p{1068,154}.g < 0.6 && p{1068,160}.g > 0.95'
xdotool click 1 mousemove --window "$window" 800 620
wait_for_frame "$pid" "$window" build/boat.png '
    p{1022,178}.r > 0.6 && p{1022,178}.g < 0.55 &&
    p{1068,178}.r < 0.55'
wait "$pid"
result=$(awk '/^tick=240 / {print $1, $2}' "$log")
test -n "$result"
# Six manual actions must leave both scheduled demo cuts intact.
grep -q 'actions=8$' "$log"
if grep -E 'Validation Error|VUID-|ERROR / SPEC' "$log"; then
    exit 1
fi

# Replay must ignore edits, even more than the live action queue can hold.
log=build/replay-window.log
"$1" --replay build/window.pfr >"$log" 2>&1 &
pid=$!
window=$(timeout 10s xdotool search --sync --onlyvisible --name '^Pixelfall$')
xdotool windowfocus "$window" mousemove --window "$window" 640 420
xdotool key --repeat 36 --delay 10 space
wait "$pid"
grep -Fq "$result " "$log"
if grep -E 'Validation Error|VUID-|ERROR / SPEC' "$log"; then
    exit 1
fi

# Fly east until the camera has scrolled beyond the first 30 columns.
# Keep the pointer still. A stamp near the right edge now belongs beyond
# the starting screen. Cutting it again must use the same world coordinates.
log=build/scroll.log
"$1" --solo >"$log" 2>&1 &
pid=$!
window=$(timeout 10s xdotool search --sync --onlyvisible --name '^Pixelfall$')
xdotool windowfocus "$window" mousemove --window "$window" 1240 100
wait_for_frame "$pid" "$window" build/scroll-start.png 'p{608,168}.g > 0.95'
xdotool key f key 3 keydown w
wait_for_frame "$pid" "$window" build/scroll-up.png 'p{608,42}.g > 0.95'
xdotool keyup w keydown d
wait_for_frame "$pid" "$window" build/scroll-east.png '
    p{700,42}.g > 0.95 && p{20,38}.r < 0.25'
xdotool keyup d key F3
# The metrics move to the bottom when the player is near the ceiling.
wait_for_frame "$pid" "$window" build/scroll-stats.png '
    p{700,50}.g > 0.95 && p{14,720}.r < 0.09 && p{14,720}.b < 0.2'
xdotool click 1 mousemove --window "$window" 640 420
wait_for_frame "$pid" "$window" build/scroll-rock.png '
    p{1240,88}.r > 0.52 && p{1240,88}.b > 0.65 && p{1240,100}.b > 0.25'
xdotool mousemove --window "$window" 1240 100 key space mousemove --window "$window" 640 420
wait_for_frame "$pid" "$window" build/scroll-cut.png 'p{1240,88}.r < 0.3 || p{1240,100}.g < 0.18'
xdotool key Escape
wait "$pid"
grep -q 'actions=3$' "$log"
if grep -E 'Validation Error|VUID-|ERROR / SPEC' "$log"; then
    exit 1
fi
