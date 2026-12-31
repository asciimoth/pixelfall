#!/usr/bin/env bash
set -euo pipefail

export PIXELFALL_LOG_LEVEL=info
demo=demos/default

export SDL_VIDEO_DRIVER=x11
export VK_DRIVER_FILES="${LAVAPIPE_ICD:?Enter nix develop first}"
export VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation
export MESA_SHADER_CACHE_DISABLE=true
test -r "$VK_LAYER_PATH/VkLayer_khronos_validation.json"

cleanup() {
    kill "$pid" 2>/dev/null || true
    if [[ -n ${late:-} ]]; then
        kill "$late" 2>/dev/null || true
        cat "${late_log:-build/late-prop.log}"
    fi
    if [[ -n ${peer:-} ]]; then
        kill "$peer" 2>/dev/null || true
        cat "${peer_log:-build/join.log}"
    fi
    if [[ -n ${stream_host:-} ]]; then
        kill -CONT "$stream_host" 2>/dev/null || true
        kill "$stream_host" 2>/dev/null || true
        cat build/stream-host.log
    fi
    cat "$log"
}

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

# Translate the terrain probes from the surface chart to the current view.
# The right rim stays clear of the boiler and gives the settled vertical offset.
room_offset() {
    local id=$1 path=$2
    magick import -window "$id" "$path"
    room_dy=$(magick "$path" -crop "1x768+$((768 + room_dx))+40" +repage txt:- |
        awk '!found && /#98A4B8 / { split($1, pos, /[,:]/); offset = pos[2] + 40 - 132; found = 1 }
             END { if (found) print offset; else exit 1 }')
}

room_frame() {
    wait_for_frame "$1" "$2" "$3" "dx=$room_dx;dy=$room_dy;$4"
}

room_input() {
    local window_id=$1
    shift
    local args=()
    while (($#)); do
        if [[ $1 == room ]]; then
            args+=(mousemove --window "$window_id" "$(($2 + room_dx))" "$(($3 + room_dy))")
            shift 3
        else
            args+=("$1")
            shift
        fi
    done
    xdotool "${args[@]}"
}

# The demo assigns its role-specific title after SDL creates the window.
demo_window() {
    local process=$1 role=$2
    timeout 10s xdotool search --sync --onlyvisible --all --pid "$process" --name "^Pixelfall [(]${role}[)]$"
}

# Recording enables hashing for the first frame that requests metrics.
"$1" run tests/ui/metrics --seed 57017 --solo --ticks 5 --record build/metrics.pfr

# Exercise real coordinate conversion, a numbered stamp and the shared room HUD.
log=build/room.log
# Keep the test independent of a running local game.
export PIXELFALL_PORT=$((20000 + RANDOM))
"$1" run "$demo" --direct --local --seed 57017 >"$log" 2>&1 &
pid=$!
trap cleanup EXIT
window=$(demo_window "$pid" host)
xdotool windowfocus "$window"
sleep 0.4
grep -q 'Vulkan device:' "$log"
grep -q "Listening on UDP $PIXELFALL_PORT" "$log"
# Select rock on the toolbar. Space outside the room must not stamp an edit.
room_dx=28
wait_for_frame "$pid" "$window" build/room-ready.png '
    p{636,414}.g > 0.95 && p{534,380}.r > 0.55'
room_offset "$window" build/room-ready.png
xdotool mousemove --window "$window" 290 830 click 1 key space
xdotool mousemove --window "$window" 828 "$((180 + room_dy))" click 1
# Keep rock selected and hover over water. Check the first stroke of
# WATER and the dark backing just to its left beside the local cursor.
xdotool mousemove --window "$window" 728 "$((232 + room_dy))"
# Both cameras frame the sun and a ridge in different sky tiles. These
# colors distinguish delivered art from the fallback gradient. Check the
# lava chamber is visible alongside the minimap in both views.
backdrop='p{854,480}.r > 0.95 && p{854,480}.g > 0.82 && p{854,480}.b < 0.7 &&
    p{574,640}.r < 0.45 && p{574,640}.b > 0.3'
wait_for_frame "$pid" "$window" build/room.png "
    $backdrop &&
    p{788,198+$room_dy}.r > 0.9 && p{786,198+$room_dy}.r < 0.1 &&
    p{312,92+$room_dy}.r > 0.95 &&
    p{228,260+$room_dy}.r > 0.8 && p{588,220+$room_dy}.b > 0.65 &&
    p{636,414}.g > 0.95 && p{642,418}.r > 0.95 &&
    p{828,168+$room_dy}.b > 0.65 && p{828,168+$room_dy}.r > 0.52"

# The Lua console and demo shortcut control the same local overlay. Check
# the chunk intersection in the sky and the tank's left Box2D edge.
xdotool key F8
xdotool type 'window.debug_render = true'
xdotool key Return F8
wait_for_frame "$pid" "$window" build/debug-host.png '
    p{12,60}.b == 1 && p{28,160}.b == 1 && p{530,400}.g == 1'
# With the minimap hidden, metrics start below the collision readout.
xdotool key m F3
wait_for_frame "$pid" "$window" build/debug-metrics.png '
    p{12,60}.b == 1 && p{8,140}.g < 0.1 && p{16,148}.g > 0.9'
xdotool key F3 m F4
wait_for_frame "$pid" "$window" build/debug-hidden.png '
    p{12,60}.b < 0.5 && p{28,160}.b < 0.5 && p{530,400}.g < 0.8'

# The join snapshot must include the host's flight mode.
xdotool key f
wait_for_frame "$pid" "$window" build/hover.png '
    p{634,436}.g > 0.95 && p{644,436}.g > 0.95'
host_dy=$room_dy

# Give the joining viewer only the local Lua modules. The sky, player robe
# and all other images must come from the host.
mkdir -p build/window-client
cp "$demo"/game.json "$demo"/{init,damage,hud,controls,palette,cursors,tools,materials,cut}.lua build/window-client/
"$1" run build/window-client --direct --local >build/join.log 2>&1 &
peer=$!
joined=$(demo_window "$peer" client)
xdotool windowfocus "$joined"
for _ in {1..50}; do
    kill -0 "$peer"
    if grep -q 'Joined as player 2' build/join.log; then break; fi
    sleep 0.1
done
grep -q 'Joined as player 2' build/join.log
wait_for_frame "$peer" "$joined" build/join.png "
    $backdrop &&
    p{256,92+$host_dy}.r > 0.95 &&
    p{772,168+$host_dy}.b > 0.65 && p{772,168+$host_dy}.r > 0.52 &&
    p{580,414}.g > 0.95 && p{636,414}.r > 0.9 && p{642,418}.g > 0.95"

# The client sees the same tank through its prediction field.
xdotool key F4
wait_for_frame "$peer" "$joined" build/debug-stream.png '
    p{12,60}.b == 1 && p{492,400}.g == 1'
xdotool key F4
wait_for_frame "$peer" "$joined" build/debug-stream-hidden.png 'p{12,60}.b < 0.5'

# Nearby suit diamonds stay distinct over the starting pool. Check the
# local brackets, sand, water and the unexplored area beyond the camera.
wait_for_frame "$peer" "$joined" build/minimap-spawn.png '
    p{1090,156}.g > 0.95 && p{1090,156}.r < 0.5 && p{1096,156}.g < 0.1 &&
    p{1102,156}.r > 0.95 && p{1102,156}.b > 0.7 && p{1020,108}.r > 0.95 &&
    p{1046,166}.r > 0.95 && p{1046,166}.b < 0.45 && p{1138,164}.b > 0.9 &&
    p{1210,156}.g < 0.15'
# The minimap intercepts clicks and cuts over terrain.
xdotool mousemove --window "$joined" 1100 110 click 1 key space
# W after a flight toggle is continuous movement, even before confirmation.
# Fly beyond the old ceiling. The scrolling map keeps the local suit
# centered even after the host leaves its live rectangle.
xdotool key f keydown w sleep 6.1 keyup w
sleep 0.4
wait_for_frame "$peer" "$joined" build/minimap-test.png '
    p{636,414}.r > 0.95 && p{642,418}.g > 0.95 &&
    p{1100,156}.r > 0.95 && p{1100,156}.b > 0.7 &&
    p{1080,142}.g > 0.25 && p{1080,142}.g < 0.35 && p{980,66}.g < 0.15'
# Hide the map to reach the terrain behind it.
xdotool key m
wait_for_frame "$peer" "$joined" build/minimap-test-hidden.png 'p{940,54}.g < 0.3'
# Descend to the gate, which stops flight. Wait for the stone rim to settle.
xdotool keydown s
wait_for_frame "$peer" "$joined" build/flight.png '
    p{636,414}.r > 0.95 && p{478,278}.r < 0.5 && p{478,280}.r > 0.55 &&
    p{582,442}.r > 0.55'
xdotool keyup s

# Dig under P2 while the pointer is elsewhere. The gate opens at the avatar.
xdotool mousemove --window "$joined" 900 400 key e
wait_for_frame "$peer" "$joined" build/dig.png '
    p{640,442}.r < 0.5 && p{582,442}.r > 0.55 && p{636,414}.r > 0.95'
# Hover below the gate with both the tank and the ledges in view.
xdotool keydown s sleep 0.88 keyup s
sleep 0.45
room_dx=-28
room_offset "$joined" build/join-hover.png

# A joined player can start the solver in an ordinary room. Shift changes
# the beam into a box. Check the blocked preview over water.
xdotool mousemove --window "$joined" 750 830 click 1 keydown Shift_L
# Straddle the waterline. Only the submerged part should be hatched.
room_input "$joined" room 1100 208
room_frame "$peer" "$joined" build/blocked.png '
    p{1094+dx,202+dy}.r > 0.95 && p{1094+dx,202+dy}.g < 0.5 && p{1094+dx,202+dy}.b < 0.5 &&
    p{1102+dx,210+dy}.r > 0.72 && p{1102+dx,210+dy}.b < 0.6 && p{1100+dx,204+dy}.r < 0.5'
# With Ctrl and Shift held the same box fits. The water loses its red hatching.
xdotool keydown Control_L
room_frame "$peer" "$joined" build/background-preview.png '
    p{1094+dx,202+dy}.r > 0.95 && p{1094+dx,202+dy}.b > 0.7 && p{1102+dx,210+dy}.r < 0.5'
xdotool keyup Control_L

# Select Box on the second page without a number shortcut.
xdotool keyup Shift_L mousemove --window "$joined" 1240 820 click 1
xdotool mousemove --window "$joined" 36 830 click 1
wait_for_frame "$peer" "$joined" build/palette.png "
    p{8,820}.r > 0.95 && p{8,820}.g > 0.7 && p{120,820}.r > 0.09 && p{120,820}.r < 0.2"
# The camera can settle one last cell during tool selection. Refresh the
# offset before placing the barrel flush against the ledge.
room_offset "$joined" build/palette.png
# Tab selects Barrel. The two hoops straddle the staves on the right ledge.
room_input "$joined" key Tab room 1068 640 click 1 room 900 600
room_frame "$peer" "$joined" build/barrel.png '
    p{76,820}.r > 0.95 && p{1068+dx,634+dy}.b > 0.7 && p{1068+dx,634+dy}.b > p{1068+dx,634+dy}.r &&
    p{1068+dx,640+dy}.r > 0.8 && p{1068+dx,640+dy}.b < 0.4 && p{1068+dx,646+dy}.b > p{1068+dx,646+dy}.r'
# Stamp the resting barrel and the rock below it. Move off both to clear the preview.
room_input "$joined" key Tab room 1068 640 click 1
room_input "$joined" room 1068 700 click 1 room 900 600
room_frame "$peer" "$joined" build/spray.png '
    p{190,820}.r > 0.95 && p{190,820}.b > 0.7 && p{882,816}.r > 0.9 &&
    p{1068+dx,640+dy}.r > 0.95 && p{1068+dx,640+dy}.g < 0.2 && p{1068+dx,640+dy}.b > 0.45 &&
    p{1068+dx,700+dy}.r > 0.95 && p{1068+dx,700+dy}.g < 0.2 && p{1068+dx,700+dy}.b > 0.45'
# Paint a quick stroke from the barrel down onto stone. Its release can
# arrive before a held sample. A second drag paints across the lower wall.
room_input "$joined" key Tab room 1068 640 mousedown 1 room 1068 664 mouseup 1
# Leave the room before the next held sample. Keep the last point on the wall,
# without drawing from there to the toolbar or back into the room on release.
room_input "$joined" room 1080 724 mousedown 1 room 1160 724 \
    mousemove --window "$joined" 1160 830 room 1160 770 mouseup 1
room_input "$joined" room 900 600
room_frame "$peer" "$joined" build/paint.png '
    p{292,820}.g > 0.9 && p{292,820}.b > 0.85 && p{878,816}.r > 0.9 &&
    p{1068+dx,640+dy}.g > 0.9 && p{1068+dx,640+dy}.r < 0.3 && p{1068+dx,658+dy}.g > 0.9 &&
    p{1120+dx,724+dy}.g > 0.9 && p{1160+dx,724+dy}.g > 0.9 && p{1080+dx,724+dy}.g > 0.9 &&
    p{1160+dx,770+dy}.g < 0.5 && p{1068+dx,700+dy}.r > 0.95 && p{1068+dx,700+dy}.g < 0.2'
# Select Blood and click above the left platform. The red pool should stay
# visible after the cursor moves away.
xdotool mousemove --window "$joined" 430 830 click 1
room_input "$joined" room 474 486 click 1 room 300 410
room_frame "$peer" "$joined" build/blood-brush.png '
    p{400,820}.r > 0.9 && p{400,820}.g < 0.4 && p{400,820}.b < 0.5 &&
    p{474+dx,490+dy}.r > 0.6 && p{474+dx,490+dy}.g < 0.2 && p{474+dx,490+dy}.b < 0.35'
# Holding the button while moving the cursor pours at the new position.
room_input "$joined" mousedown 1 room 246 410
room_frame "$peer" "$joined" build/blood-pour.png '
    p{246+dx,418+dy}.r > 0.6 && p{246+dx,418+dy}.g < 0.2 && p{246+dx,418+dy}.b < 0.35'
xdotool mouseup 1
# A fir pins its base just above the right ledge without holding Ctrl.
room_input "$joined" key Tab room 1100 650 click 1 room 900 600
room_frame "$peer" "$joined" build/join-fir.png '
    p{490,820}.g > 0.8 && p{1100+dx,552+dy}.g > p{1100+dx,552+dy}.r &&
    p{1100+dx,640+dy}.r > 0.4 && p{1100+dx,640+dy}.g < 0.4 && p{1100+dx,640+dy}.b < 0.3'
# Cycle through the last prop tools before opening the page of Ice Cube, Heat, Cool and Mix.
xdotool key Tab
wait_for_frame "$peer" "$joined" build/bomb-tool.png '
    p{560,820}.r > 0.95 && p{560,820}.g > 0.5 && p{560,820}.b < 0.4'
xdotool key Tab
wait_for_frame "$peer" "$joined" build/stone-tool.png '
    p{652,820}.r > 0.7 && p{652,820}.b > 0.8'
xdotool key Tab
wait_for_frame "$peer" "$joined" build/trolley-tool.png '
    p{760,820}.g > 0.8 && p{760,820}.b > 0.95'
xdotool key Tab
wait_for_frame "$peer" "$joined" build/ice-cube-tool.png '
    p{8,820}.r < 0.5 && p{8,820}.g > 0.7 && p{8,820}.b > 0.95'
xdotool key Tab
wait_for_frame "$peer" "$joined" build/heat-tool.png '
    p{156,820}.r > 0.95 && p{156,820}.g > 0.5 && p{156,820}.b < 0.4'
# Heat ignites the fir without placing fire in the air above it. Check the
# flame tip and two distinct fire shades on the fir itself.
room_input "$joined" room 1100 552 click 1 room 900 600
room_frame "$peer" "$joined" build/join-fir-burning.png '
    p{1100+dx,548+dy}.r > 0.6 && p{1100+dx,548+dy}.r > p{1100+dx,548+dy}.b + 0.25 &&
    p{1100+dx,552+dy}.r > 0.95 && p{1100+dx,554+dy}.r > 0.95 &&
    abs(p{1100+dx,552+dy}.g - p{1100+dx,554+dy}.g) > 0.02'
xdotool key Tab
wait_for_frame "$peer" "$joined" build/cool-tool.png '
    p{238,820}.b > 0.95 && p{238,820}.r < 0.5'
xdotool key Tab
wait_for_frame "$peer" "$joined" build/mix-tool.png '
    p{334,820}.b > 0.95 && p{334,820}.r > 0.75 && p{334,820}.g > 0.55'
xdotool key Tab
room_frame "$peer" "$joined" build/bottle-tool.png '
    p{393,820}.g > 0.9 && p{393,820}.b > 0.95 &&
    p{784+dx,484+dy}.b > p{784+dx,461+dy}.b + 0.15 &&
    p{962+dx,484+dy}.b > p{962+dx,461+dy}.b + 0.15'
xdotool key 1 shift+Tab Tab
wait_for_frame "$peer" "$joined" build/palette-keyboard.png "
    p{8,820}.r > 0.95 && p{290,820}.r > 0.09 && p{290,820}.r < 0.2"
xdotool key 9 Tab
# Scroll back over the toolbar. The original page returns and Box stays active.
xdotool mousemove --window "$joined" 600 830 click 4
room_input "$joined" room 1120 646 click 1 room 1050 600
room_frame "$peer" "$joined" build/join-box.png '
    p{1116+dx,646+dy}.r > 0.6 && p{1116+dx,646+dy}.g < 0.55 && p{1096+dx,646+dy}.r < 0.5 &&
    p{290,820}.r > 0.09 && p{290,820}.r < 0.2'
# A Ctrl-click places a dim beam. A regular beam can overlap its right end.
room_input "$joined" key 7 keydown Control_L room 836 486 click 1 keyup Control_L
room_input "$joined" room 900 486 click 1 room 800 400
room_frame "$peer" "$joined" build/background.png '
    p{800+dx,480+dy}.r > 0.65 && p{800+dx,480+dy}.r < 0.72 &&
    p{854+dx,480+dy}.r > 0.95 && p{920+dx,480+dy}.r > 0.95'
# The right tank stays blue over the submerged beam, with the wood tint visible.
room_input "$joined" keydown Control_L room 1100 232 click 1 keyup Control_L
room_input "$joined" room 800 400
room_frame "$peer" "$joined" build/background-water.png '
    p{1100+dx,252+dy}.r > p{1160+dx,252+dy}.r + 0.14 &&
    p{1100+dx,252+dy}.b > 0.6 && p{1100+dx,252+dy}.b > p{1100+dx,252+dy}.r + 0.18'
# Grab mode outlines the submerged beam and the edge between the two dry beams.
room_input "$joined" key 8 room 1100 258
room_frame "$peer" "$joined" build/background-grab.png '
    p{1064+dx,252+dy}.r > 0.95 && p{1064+dx,252+dy}.b > 0.7 &&
    p{852+dx,486+dy}.b > 0.7 && p{850+dx,486+dy}.b < 0.5'
room_input "$joined" mousedown 1 room 1100 160
room_frame "$peer" "$joined" build/background-lift.png '
    p{1070+dx,160+dy}.r > 0.48 && p{1070+dx,160+dy}.b < 0.4 && p{1100+dx,252+dy}.r < 0.3'
xdotool mouseup 1
xdotool mousemove --window "$joined" 1240 820 click 1 key 1

# A third player joins after the box exists, makes a cut and stays through
# the final edits. Its first confirmed action must come from live play.
"$1" run "$demo" --direct --headless --demo --join 127.0.0.1 "$PIXELFALL_PORT" >build/late-prop.log 2>&1 &
late=$!
for _ in {1..50}; do
    kill -0 "$late"
    if grep -q 'Player 3 joined' "$log"; then break; fi
    sleep 0.1
done
grep -q 'Player 3 joined' "$log"

# A 768 x 792 window fits 512 x 480 world cells at 1.5x. Keep the pointer
# still while the stream changes shape, then cut the host's rock.
rock_x=$(((800 + room_dx - 128) * 3 / 4))
rock_y=$(((180 + room_dy + 96) * 3 / 4))
xdotool mousemove --window "$joined" "$rock_x" "$rock_y" windowsize --sync "$joined" 768 792
wait_for_frame "$peer" "$joined" build/resized.png "
    p{$rock_x,$rock_y}.g > 0.25 && p{$rock_x,$rock_y}.b > 0.33 && p{8,760}.r > 0.95"
xdotool key space mousemove --window "$joined" 500 200
wait_for_frame "$peer" "$joined" build/cut.png "
    p{$rock_x,$rock_y}.g < 0.25"
# Restore the map and check its corner trim, player and fog at the new right edge.
xdotool key m
wait_for_frame "$peer" "$joined" build/minimap-resized.png '
    p{510,41}.g > 0.7 && p{634,117}.r > 0.95 && p{750,55}.g < 0.15'
# Both limits fit at 1x. Check the centered suit and the toolbar near the bottom.
xdotool windowsize --sync "$joined" 384 688
wait_for_frame "$peer" "$joined" build/portrait.png '
    p{190,335}.r > 0.95 && p{190,335}.b > 0.7 && p{5,665}.r > 0.95'
# Select Liquid Propane from Sand. Leave a full column before the damage counter.
xdotool key --repeat 21 shift+Tab
wait_for_frame "$peer" "$joined" build/portrait-material.png '
    p{184,6}.r > 0.7 && p{296,6}.r < 0.1 && p{304,6}.r > 0.5 && p{5,665}.b > 0.95'
xdotool key 1
# The portrait toolbar puts Fire first on page two. Keep it selected through
# the next resize. Check the T in STREAM stays at the normal 8-pixel scale.
xdotool mousemove --window "$joined" 368 668 click 1 mousemove --window "$joined" 24 670 click 1 key F3
# In portrait mode the readout, minimap and metrics stack vertically.
xdotool key F4
wait_for_frame "$peer" "$joined" build/portrait-debug.png '
    p{6,30}.b == 1 && p{211,71}.g > 0.7 && p{16,181}.g > 0.9 && p{19,187}.g > 0.9'
xdotool key F4
wait_for_frame "$peer" "$joined" build/portrait-metrics.png '
    p{5,665}.r > 0.95 && p{5,665}.g < 0.55 &&
    p{16,137}.g > 0.9 && p{19,143}.g > 0.9 && p{378,170}.g < 0.1'
# Click and cut inside the panel. Neither should add to the final action count.
xdotool mousemove --window "$joined" 100 151 click 1 key space
xdotool key F3 windowsize --sync "$joined" 896 322
wait_for_frame "$peer" "$joined" build/wide.png '
    p{446,152}.r > 0.95 && p{446,152}.b > 0.7 && p{245,299}.r > 0.95 && p{245,299}.g < 0.55'

# Return focus to the host before testing two taps and an immediate exit.
xdotool windowraise "$window" windowfocus --sync "$window" \
    mousemove --window "$window" 1168 "$((210 + host_dy))" key F3
sleep 0.1
# Both taps must be sealed and reach the peer.
xdotool key --delay 0 space mousedown 3 mouseup 3 key --delay 0 Escape
wait "$pid"
wait "$peer"
wait "$late"
grep -Eq 'actions=[1-9][0-9]*$' build/late-prop.log
late=
grep -q 'actions=4$' "$log"
grep -q 'actions=20$' build/join.log
grep -q ' INFO room ejected=' "$log"
grep -Eq ' INFO Joined as player 3 at tick [1-9]' build/late-prop.log
result=$(awk '/ INFO tick=[0-9]+ dropped=/ { print $3 }' "$log")
test -n "$result"
for client in build/join.log build/late-prop.log; do
    grep -Eq " INFO $result stream rx=[1-9]" "$client"
done
if grep -E 'Validation Error|VUID-|ERROR / SPEC' "$log" build/join.log; then
    exit 1
fi

# Holding the brush takes over from the demo. Check both the initial tap
# and the rock painted after moving with the mouse button still down.
peer=
log=build/demo.log
# Allow the boat to settle after the software renderer has captured the
# intermediate frames. Five seconds still includes exactly two demo cuts.
demo_ticks=300
"$1" run "$demo" --direct --seed 57017 --solo --beam --demo --ticks "$demo_ticks" --record build/window.pfr >"$log" 2>&1 &
pid=$!
window=$(demo_window "$pid" host)
room_dx=28
xdotool windowmove "$window" 0 0 windowfocus "$window"
wait_for_frame "$pid" "$window" build/demo-ready.png '
    p{636,414}.g > 0.95'
xdotool key m key f
wait_for_frame "$pid" "$window" build/demo-hover.png '
    p{634,436}.g > 0.95 && p{644,436}.g > 0.95'
room_offset "$window" build/demo-ready.png
room_input "$window" room 800 180 key 3 mousedown 1
room_input "$window" room 830 180
room_frame "$pid" "$window" build/demo.png '
    p{800+dx,168+dy}.b > 0.65 && p{800+dx,168+dy}.r > 0.52 &&
    p{830+dx,174+dy}.g > 0.25 && p{830+dx,174+dy}.g < 0.4'
xdotool mouseup 1
# --beam and --demo together must still allow movement and prop tools.
# Place a beam just above the right platform and lift it by its center.
room_input "$window" key 7 room 868 480 click 1
room_input "$window" room 880 380
room_frame "$pid" "$window" build/placement.png '
    p{846+dx,482+dy}.r > 0.6 && p{846+dx,482+dy}.g < 0.55 && p{846+dx,482+dy}.b < 0.4 &&
    p{704,820}.r > 0.9'
# Grab mode outlines free props and accepts a click just above the beam.
room_input "$window" key 8 room 868 476
room_frame "$pid" "$window" build/grab-ready.png '
    p{846+dx,480+dy}.r < 0.5 && p{846+dx,480+dy}.g > 0.95 && p{846+dx,480+dy}.b > 0.8 &&
    p{660+dx,286+dy}.r > 0.9 && p{660+dx,286+dy}.b < 0.6 &&
    p{712,12}.g > 0.95 && p{712,12}.b > 0.8'
xdotool key 7 mousedown 2
room_input "$window" room 880 380
room_frame "$pid" "$window" build/grab.png '
    p{820,820}.g > 0.8 && p{820,820}.b > 0.75 &&
    p{846+dx,482+dy}.r < 0.48 && p{880+dx,380+dy}.g > 0.9'
# The toolbar and window edge must both preserve the grab. Release on the
# desktop below the window. The final action count includes this toss.
xdotool mousemove --window "$window" 1020 830
wait_for_frame "$pid" "$window" build/grab-toolbar.png '
    p{820,820}.g > 0.8 && p{820,820}.b > 0.75 && p{936,820}.r > 0.16'
xdotool mousemove 1160 874
wait_for_frame "$pid" "$window" build/grab-outside.png '
    p{820,820}.g > 0.8 && p{820,820}.b > 0.75 && p{936,820}.r < 0.16'
xdotool mouseup 2
wait_for_frame "$pid" "$window" build/toss-outside.png 'p{704,820}.r > 0.9'
# The boat preview shows the bottom and both sides, with room inside.
room_input "$window" key 9 room 1068 160
room_frame "$pid" "$window" build/boat-preview.png '
    p{936,820}.r > 0.9 && p{1020+dx,154+dy}.g > 0.95 && p{1114+dx,154+dy}.g > 0.95 &&
    p{1068+dx,154+dy}.g < 0.6 && p{1068+dx,160+dy}.g > 0.95'
room_input "$window" click 1 room 800 620
room_frame "$pid" "$window" build/boat.png '
    p{1022+dx,178+dy}.r > 0.6 && p{1022+dx,178+dy}.g < 0.55 &&
    p{1068+dx,178+dy}.r < 0.55'
wait "$pid"
result=$(awk -v end="tick=$demo_ticks" '$3 == end {print $3, $4}' "$log")
test -n "$result"
# Six manual actions must leave both scheduled demo cuts intact.
grep -q 'actions=8$' "$log"
if grep -E 'Validation Error|VUID-|ERROR / SPEC' "$log"; then
    exit 1
fi

# Replay must ignore edits, even more than the live action queue can hold.
log=build/replay-window.log
"$1" run "$demo" --direct --replay build/window.pfr >"$log" 2>&1 &
pid=$!
window=$(demo_window "$pid" host)
xdotool windowfocus "$window" mousemove --window "$window" 640 420
xdotool key --repeat 36 --delay 10 space
wait "$pid"
grep -Fq "$result " "$log"
if grep -E 'Validation Error|VUID-|ERROR / SPEC' "$log"; then
    exit 1
fi

# Fly diagonally into the western sky. Stamp rock at negative world X,
# then cut it while hovering. The map should still follow the player.
log=build/scroll.log
mkdir -p build/scroll
cp "$demo"/{damage,hud,controls,palette,cursors,tools,materials,cut}.lua build/scroll/
cat >build/scroll/init.lua <<'LUA'
game.name = "Westward"
require("materials")
game.seed = 57017
world.map_generator {{kind="fill", y=581, height=1}}
window.margin_top = 20
window.margin_bottom = 28
local tools = require("tools")
for i = #tools, 1, -1 do
    if tools[i].first then table.remove(tools, i) end
end
tools[#tools + 1] = {name="STONE COLUMN", first=200, count=2,
                     background=true, bottom=true, color=0x131933}
for i=1,2 do
    local p = asset.prop {width=12*i, height=8*i, material="rock", anchor="bottom"}
    asset.bind_placement(199+i, p, true)
end
require("hud")
function game.on_start() world.place_player(0, 317, 571) end
LUA
"$1" run build/scroll --solo >"$log" 2>&1 &
pid=$!
window=$(timeout 10s xdotool search --sync --onlyvisible --name '^Westward$')
xdotool windowfocus "$window" mousemove --window "$window" 400 420
wait_for_frame "$pid" "$window" build/scroll-start.png 'p{636,414}.g > 0.95'
# A two-size tool starts at its largest variant with the default radius of six.
# One wheel step must shrink the outline. Place the small rock behind the grid.
xdotool key shift+Tab mousemove --window "$window" 400 300
wait_for_frame "$pid" "$window" build/column-large.png 'p{376,284}.g > 0.95'
xdotool click 5 keydown ctrl
wait_for_frame "$pid" "$window" build/column-small.png '
    p{388,292}.g > 0.95 && p{376,284}.g < 0.6'
xdotool click 1 keyup ctrl mousemove --window "$window" 400 420
wait_for_frame "$pid" "$window" build/column-placed.png '
    p{400,292}.r > 0.4 && p{400,292}.r < 0.45 && p{400,292}.b > 0.5'
xdotool key f key 3 click --repeat 5 --delay 20 4 keydown w keydown a sleep 4.2 keyup w keyup a
sleep 0.5
wait_for_frame "$pid" "$window" build/scroll-west.png '
    p{636,414}.g > 0.95 && p{400,420}.g < 0.55 &&
    p{1100,156}.g > 0.95 && p{1100,156}.r < 0.5'
xdotool click 1 mousemove --window "$window" 780 330
wait_for_frame "$pid" "$window" build/scroll-rock.png '
    p{400,408}.r > 0.52 && p{400,408}.b > 0.65 && p{400,420}.b > 0.25'
xdotool mousemove --window "$window" 400 420 key space mousemove --window "$window" 780 330
wait_for_frame "$pid" "$window" build/scroll-cut.png 'p{400,408}.r < 0.3'
# Let the painted fire expire in open air. Sparks should still rise from the
# hovering player until a water brush touches the suit.
xdotool key 5 mousemove --window "$window" 640 420 click 1 mousemove --window "$window" 780 330
sleep 1.2
wait_for_frame "$pid" "$window" build/burning.png '
    p{640,414}.r > 0.95 && p{640,414}.g < 0.6'
magick build/burning.png -crop 40x40+620+396 -format %c histogram:info:- | grep '#FF4227'
xdotool key 2 mousemove --window "$window" 640 420 click 1 mousemove --window "$window" 780 330
wait_for_frame "$pid" "$window" build/quenched.png 'p{640,414}.g > 0.95'
xdotool key Escape
wait "$pid"
grep -q 'actions=6$' "$log"
if grep -E 'Validation Error|VUID-|ERROR / SPEC' "$log"; then
    exit 1
fi

# A remote player sees a local preview while the stream host is paused.
# Once the host resumes, the same rock has its confirmed, shaded top edge.
log=build/stream-client.log
"$1" run "$demo" --direct --seed 57017 --headless --host "$PIXELFALL_PORT" --beam --ticks 180 >build/stream-host.log 2>&1 &
stream_host=$!
"$1" run "$demo" --direct --join 127.0.0.1 "$PIXELFALL_PORT" >"$log" 2>&1 &
pid=$!
window=$(demo_window "$pid" client)
xdotool windowfocus "$window"
wait_for_frame "$pid" "$window" build/stream-ready.png '
    p{636,414}.r > 0.95 && p{636,414}.g < 0.6 && p{1138,164}.b > 0.9 &&
    p{1046,166}.r > 0.95 && p{1200,96}.g < 0.15'
xdotool key f key 3 key F3 mousemove --window "$window" 550 190
sleep 0.4
kill -STOP "$stream_host"
xdotool click 1 mousemove --window "$window" 450 320
wait_for_frame "$pid" "$window" build/stream-preview.png '
    p{550,178}.r > 0.35 && p{550,178}.r < 0.5 && p{550,178}.b > 0.5'
# Select Bomb while the host cannot answer the first mask request. The
# neutral bounds should become a rounded player-colored outline on delivery.
xdotool mousemove --window "$window" 660 190 key 9 Tab Tab Tab Tab Tab Tab Tab
wait_for_frame "$pid" "$window" build/preview-pending.png '
    p{650,180}.r > 0.58 && p{650,180}.r < 0.62 && p{650,180}.b > 0.77 &&
    p{660,180}.g > 0.65 && p{660,180}.g < 0.69'
kill -CONT "$stream_host"
wait_for_frame "$pid" "$window" build/preview-delivered.png '
    p{650,180}.r < 0.9 && p{660,180}.r > 0.95 && p{660,180}.b > 0.7'
wait_for_frame "$pid" "$window" build/stream.png '
    p{550,178}.r > 0.52 && p{550,178}.b > 0.65 &&
    p{636,414}.r > 0.95 && p{636,414}.g < 0.6 &&
    p{1100,156}.r > 0.95'
xdotool key Escape
wait "$pid"
grep -q 'actions=2$' "$log"
wait "$stream_host"
stream_host=
if grep -E 'Validation Error|VUID-|ERROR / SPEC' "$log"; then
    exit 1
fi

# A second local window sees the host's loading stripes. A paint preview
# over the hopper floor should appear only after the real rock arrives.
log=build/slow-room.log
peer_log=build/slow-join.log
"$1" run "$demo" --direct --local --seed 57017 --slow-chunks >"$log" 2>&1 &
pid=$!
window=$(demo_window "$pid" host)
# Pending chunks and the distant world both stay unexplored.
wait_for_frame "$pid" "$window" build/slow-map-loading.png '
    p{1046,166}.g < 0.15 && p{1090,162}.b > 0.9 && p{1210,156}.g < 0.15'
"$1" run "$demo" --direct --local >"$peer_log" 2>&1 &
peer=$!
joined=$(demo_window "$peer" client)
xdotool windowfocus "$joined" key 9 Tab Tab Tab Tab \
    mousemove --window "$joined" 254 554
wait_for_frame "$peer" "$joined" build/slow-loading.png '
    p{308,818}.g > 0.9 && p{254,554}.g < 0.25 && p{254,554}.b > 0.24 &&
    p{580,414}.g > 0.95 && p{636,414}.r > 0.9'
wait_for_frame "$peer" "$joined" build/slow-loaded.png '
    p{254,554}.g > 0.65 && p{254,554}.b > 0.65 && p{180,510}.r > 0.8'
# The hopper appears once installed. Terrain beyond the camera stays hidden.
xdotool windowraise "$window"
wait_for_frame "$pid" "$window" build/slow-map-loaded.png '
    p{1046,166}.r > 0.95 && p{1046,166}.b < 0.45 && p{1210,156}.g < 0.15'
grep -q " INFO Listening on UDP $PIXELFALL_PORT" "$log"
grep -q ' INFO Joined as player 2 .* (stream)' "$peer_log"
# Interrupt a held paint stroke. Its final stamp must reach the host before leaving.
xdotool windowraise "$joined" windowfocus "$joined"
xdotool mousemove --window "$joined" 254 554 mousedown 1 mousemove --window "$joined" 280 554
sleep 0.15
kill -INT "$peer"
wait "$peer"
xdotool mouseup 1
grep -q 'actions=2$' "$peer_log"
for _ in {1..50}; do
    if grep -q ' INFO Player 2 disconnected' "$log"; then break; fi
    sleep 0.02
done
grep -q ' INFO Player 2 disconnected' "$log"

peer_log=build/slow-rejoin.log
# Rejoin with debug logging enabled.
"$1" run "$demo" --direct --local --log-level debug >"$peer_log" 2>&1 &
peer=$!
for _ in {1..50}; do
    if grep -q ' INFO Joined as player 2 ' "$peer_log"; then break; fi
    sleep 0.1
done
grep -q ' INFO Joined as player 2 ' "$peer_log"
xdotool windowfocus "$window" key Escape
wait "$pid"
wait "$peer"
result=$(awk '/ INFO tick=/ { print $3 }' "$log")
grep -Eq " INFO $result stream rx=[1-9]" "$peer_log"
if grep -E 'Validation Error|VUID-|ERROR / SPEC' "$log" build/slow-join.log "$peer_log"; then
    exit 1
fi

# A game without tools chooses which cursors to draw on a joining client.
# Escape changes the visibility policy and Z quits. The two headless members
# publish fixed targets, one on the viewer's team and one on another team.
log=build/cursor-host.log
peer_log=build/cursor-window.log
late_log=build/cursor-third.log
"$1" run tests/ui --headless --host "$PIXELFALL_PORT" >"$log" 2>&1 &
pid=$!
for _ in {1..100}; do
    if grep -q 'Listening on UDP' "$log"; then break; fi
    sleep 0.02
done
"$1" run tests/ui --join 127.0.0.1 "$PIXELFALL_PORT" >"$peer_log" 2>&1 &
peer=$!
window=$(timeout 10s xdotool search --sync --onlyvisible --name '^Cursor test$')
xdotool windowfocus "$window"
wait_for_frame "$peer" "$window" build/cursor-ready.png 'p{200,200}.g == 1 && p{280,200}.g == 1'
"$1" run tests/ui --headless --join 127.0.0.1 "$PIXELFALL_PORT" >"$late_log" 2>&1 &
late=$!
wait_for_frame "$peer" "$window" build/cursor-all.png '
    p{200,200}.g == 1 && p{280,200}.g == 1 && p{360,200}.g == 1 &&
    p{60,60}.r == 1 && p{60,50}.g == 1 && p{66,68}.g == 1 && p{60,52}.g == 0 &&
    p{444,560}.b == 1 && p{300,416}.b == 1 &&
    p{204,100}.r == 1 && p{196,100}.r == 0 && p{226,100}.r == 0 &&
    p{204,159}.g == 1 && p{204,156}.g == 0'
test "$(magick build/cursor-all.png -crop 520x704+760+20 -format '%[max]' info:)" = 0
for x in 200 400; do
    test "$(magick build/cursor-all.png -crop "128x64+${x}+20" -format '%[max]' info:)" != 0
done
xdotool key Escape
wait_for_frame "$peer" "$window" build/cursor-team.png '
    p{200,200}.g == 1 && p{280,200}.g == 1 && p{360,200}.g == 0'
xdotool key p
wait_for_frame "$peer" "$window" build/cursor-personal.png '
    p{200,200}.g == 0 && p{280,200}.g == 1 && p{360,200}.g == 0'
xdotool key h
wait_for_frame "$peer" "$window" build/cursor-hidden.png 'p{280,200}.g == 0 && p{20,20}.r == 1'
xdotool key Right mousemove --window "$window" 440 288
wait_for_frame "$peer" "$window" build/cursor-manual.png 'p{320,200}.g == 1'
xdotool click 1
wait_for_frame "$peer" "$window" build/cursor-follow.png 'p{320,200}.g == 0 && p{440,176}.g == 1'
xdotool key z
wait "$peer"
peer=
test "$(grep -c 'Received final key' "$log")" = 1
kill -INT "$pid"
wait "$pid"
wait "$late"
late=

start_demo() {
    log=build/$2.log
    "$1" run "demos/$2" --solo >"$log" 2>&1 &
    pid=$!
    window=$(timeout 10s xdotool search --sync --onlyvisible --pid "$pid")
    xdotool windowfocus "$window"
}

# A UI-only window still receives camera geometry, control changes and input.
# Nested clips restrict a grid without shifting its origin, then restore the parent.
log=build/overlay.log
mkdir -p build/overlay
cat >build/overlay/init.lua <<'LUA'
game.name = "Overlay"
window.render_world = false
local ready, frames = false, 0
function window.on_event(e)
    if e.kind == "refresh" and e.editable then
        assert(not ready)
        ready = true
    end
    return e.kind == "key_down" and e.key == "Escape"
end
function window.on_preview() error("unexpected world preview") end
function window.on_draw(f, ui)
    assert(f.left and f.world_top and f.tick and not f.connecting)
    assert(not f.players and not f.pending and not f.rtt and not f.active)
    if not ready then return end
    frames = frames + 1
    if frames == 1 then
        window.cursor = "pointer"
        assert(not pcall(ui.cursor, -1, 0, 0))
        assert(not pcall(ui.cursor, 33, 0, 0))
        assert(not pcall(ui.cursor, 3, 0, 0, 1))
        assert(ui.cursor(0, 0xff0000, 0))
        return
    elseif frames == 2 then
        assert(ui.cursor(32, 0xffffff, 0, true))
        assert(ui.cursor(32, 0xffffff, 0, true))
        return
    end
    assert(window.cursor == "pointer" and window.cursor_visible)
    assert(not pcall(ui.pop_clip))
    assert(not pcall(ui.grid, 0, 0, 10, 10, 0, 0))
    assert(not pcall(ui.grid, 0, 0, 10, 10, 2^31, 0))
    local max = 2^31-1
    ui.push_clip(80, 10, max, max)
    ui.grid(-65536+90, 10, max, max, 65536, 0xff0000)
    ui.ring(max, 40, max-100, 0x00ff00)
    ui.rect(-65536, 60, 65647, 1, 0x0000ff)
    ui.line(-2^31, 70, max, 70, 0xff0000)
    ui.rect(-2^30, -2^30, max, max, 0xffffff, true)
    ui.pop_clip()
    ui.push_clip(10, 10, 30, 30)
    for i = 1, 128 do ui.push_clip(15, 15, 40, 40) end
    ui.grid(-65537, -65537, max, max, 8, 0xff0000)
    for i = 1, 128 do ui.pop_clip() end
    ui.rect(0, 0, 50, 12, 0x00ff00)
    ui.push_clip(50, 50, 10, 10)
    ui.rect(0, 0, 100, 100, 0xffffff)
    ui.pop_clip()
    ui.pop_clip()
    ui.grid(10, 50, 17, 17, 1, 0x0000ff)
    ui.grid(0, 0, 0, 100, 1, 0xffffff)
    -- The next frame must start with an empty stack.
    ui.push_clip(0, 0, 1, 1)
end
LUA
"$1" run build/overlay --solo >"$log" 2>&1 &
pid=$!
window=$(timeout 10s xdotool search --sync --onlyvisible --name '^Overlay$')
xdotool windowfocus "$window"
wait_for_frame "$pid" "$window" build/overlay.png '
    p{30,30}.r == 1 && p{78,78}.r == 1 && p{32,32}.r == 0 && p{94,94}.r == 0 &&
    p{20,20}.g == 1 && p{18,20}.g == 0 && p{80,20}.g == 0 && p{100,100}.r == 0 &&
    p{52,132}.b == 1 && p{54,132}.b == 0 && p{0,0}.r == 0 &&
    p{180,20}.r == 1 && p{200,80}.g == 1 && p{202,82}.g == 1 &&
    p{220,120}.b == 1 && p{222,120}.b == 0 &&
    p{160,140}.r == 1 && p{158,140}.r == 0 && p{160,100}.r == 0'
xdotool key Escape
wait "$pid"

# Reserved keys, captured input and startup output over an opaque, clipped UI.
log=build/console.log
"$1" run tests/ui/console --solo >"$log" 2>&1 &
pid=$!
window=$(timeout 10s xdotool search --sync --onlyvisible --name '^Console test$')
xdotool windowfocus "$window"
wait_for_frame "$pid" "$window" build/console-ready.png 'p{640,20}.r > 0.5'
xdotool key F8
wait_for_frame "$pid" "$window" build/console-open.png 'p{640,20}.r < 0.2 && p{640,384}.g > 0.8'
test "$(magick build/console-open.png -crop 240x100+40+220 -format '%[fx:maxima>0.6]' info:)" = 1
xdotool mousemove --window "$window" 530 660 click 4 click 1
xdotool type 'total = total + '
xdotool key F8
wait_for_frame "$pid" "$window" build/console-hidden.png 'p{640,20}.r > 0.5'
xdotool key F8 2 Return
wait_for_frame "$pid" "$window" build/console.png 'p{40,610}.g == 1'
xdotool key Up Return
wait_for_frame "$pid" "$window" build/console-history.png 'p{40,610}.b == 1'
# Edit the first line of a multiline command without recalling history.
xdotool type 'local n = 1'
xdotool key shift+Return
xdotool type 'total = total - n'
xdotool key Up End BackSpace 2 Return
wait_for_frame "$pid" "$window" build/console-edited.png 'p{40,610}.g == 1'
# Closing with a key and button still held must swallow their releases.
xdotool keydown x mousedown 1 sleep 0.1 key Escape sleep 0.1 keyup x mouseup 1
wait_for_frame "$pid" "$window" build/console-resume.png 'p{640,20}.r > 0.5'
xdotool key q
wait "$pid"
if grep -E 'Validation Error|VUID-|ERROR / SPEC' "$log"; then exit 1; fi

# A local request reaches the host through the same handler used by clients.
start_demo "$1" messages
wait_for_frame "$pid" "$window" build/messages-ready.png 'p{120,112}.b > 0.2'
xdotool key p
wait_for_frame "$pid" "$window" build/messages.png '
    p{1070,108}.g > 0.85 && p{210,156}.r > 0.95'
xdotool key Escape
wait "$pid"

# A selected field survives cut, clipboard paste and a round trip through Tab.
start_demo "$1" chat
# Check the TrueType bubble and the solid and empty pixels in the atlas R.
wait_for_frame "$pid" "$window" build/chat-focus.png '
    p{32,646}.g > 0.45 && p{70,26}.g > 0.75 &&
    p{113,15}.r > 0.85 && p{119,20}.r < 0.25'
xdotool key Tab
wait_for_frame "$pid" "$window" build/chat-blur.png 'p{32,646}.g < 0.25'
xdotool key Tab
xdotool type 'Clipboard'
xdotool key ctrl+a ctrl+x ctrl+v ctrl+a
wait_for_frame "$pid" "$window" build/chat-selection.png 'p{60,664}.b > 0.45'
# Click Strike, keeping the selection inside its markers. Undo restores the
# original selection, then use the keyboard to send it in bold.
xdotool mousemove --window "$window" 1238 738 click 1
wait_for_frame "$pid" "$window" build/chat-strike.png '
    p{1238,738}.g > 0.25 && p{60,664}.b < 0.4 && p{108,664}.b > 0.45'
xdotool key ctrl+z
wait_for_frame "$pid" "$window" build/chat-undo.png 'p{60,664}.b > 0.45'
xdotool key ctrl+b
xdotool key Return
wait_for_frame "$pid" "$window" build/chat.png 'p{50,130}.g > 0.75 && p{60,664}.b < 0.4'
# Fourteen copies of "Clipboard" exceed 120 bytes. Both the byte counter
# and the warning should turn amber, even while hovering over a tool.
for _ in {1..14}; do xdotool key ctrl+v; done
wait_for_frame "$pid" "$window" build/chat-limit.png '
    p{996,36}.r == 1 && p{996,36}.b < 0.6 && p{48,732}.r == 1 && p{48,732}.b < 0.6'
xdotool key Escape
wait "$pid"

# Read back two revisions of one canvas, a catalog ID and name, and a handle.
log=build/images.log
"$1" run tests/ui/images --solo >"$log" 2>&1 &
pid=$!
window=$(timeout 10s xdotool search --sync --onlyvisible --pid "$pid")
xdotool windowfocus "$window"
wait_for_frame "$pid" "$window" build/images.png '
    p{300,0}.r > 0.9 && p{8,16}.r < 0.1 && p{10,16}.r > 0.95 &&
    p{39,16}.r > 0.95 && p{40,16}.r < 0.1 &&
    p{90,16}.g > 0.22 && p{90,16}.g < 0.28 &&
    p{170,16}.r > 0.95 && p{210,16}.b > 0.45 && p{250,16}.g > 0.9'
xdotool key Escape
wait "$pid"

# The generated postcard uses a canvas with nearest scaling and two fonts.
# Cycle its palette in place and verify that the renderer uploads the edit.
start_demo "$1" afterglow
wait_for_frame "$pid" "$window" build/afterglow.png '
    p{48,24}.r > 0.9 && p{888,44}.r > 0.9 && p{1138,720}.r > 0.95 && p{1138,720}.g < 0.5'
xdotool key h
wait_for_frame "$pid" "$window" build/afterglow-hue.png 'p{1138,720}.g > 0.75'
xdotool key Escape
wait "$pid"

# The drawing stays on the canvas after the pointer moves, until undo.
start_demo "$1" drawing
wait_for_frame "$pid" "$window" build/sketchpad.png 'p{280,400}.g > 0.85'
xdotool key c
wait_for_frame "$pid" "$window" build/cleared.png 'p{280,400}.g < 0.5'
xdotool key 2 mousemove --window "$window" 400 300 mousedown 1 \
    mousemove --window "$window" 600 500 mouseup 1 mousemove --window "$window" 720 500
wait_for_frame "$pid" "$window" build/drawing.png '
    p{500,300}.g > 0.85 && p{400,400}.g > 0.85 && p{500,400}.g < 0.5'
xdotool key z
wait_for_frame "$pid" "$window" build/undo.png 'p{500,300}.g < 0.5 && p{400,400}.g < 0.5'
xdotool key Escape
wait "$pid"

# A tinted world cursor and a separate minimap overlay share one frame.
start_demo "$1" hud
xdotool mousemove --window "$window" 810 450
wait_for_frame "$pid" "$window" build/hud.png '
    p{818,458}.r > 0.5 && p{1100,146}.r > 0.45'
xdotool key m
wait_for_frame "$pid" "$window" build/hud-hidden.png 'p{1100,146}.r < 0.45'

# Choose a blue box, restore the map by checkbox, and drag beyond the slider.
xdotool mousemove --window "$window" 200 252 click 1 mousemove --window "$window" 268 308 click 1 \
    mousemove --window "$window" 64 404 click 1 mousemove --window "$window" 264 184 mousedown 1 \
    mousemove --window "$window" 810 450 mouseup 1
wait_for_frame "$pid" "$window" build/hud-box.png '
    p{50,134}.b > 0.95 && p{50,134}.r < 0.5 && p{1100,146}.r > 0.45 &&
    p{776,416}.b > 0.95 && p{776,416}.r < 0.5'

# Dragging off Reset cancels the click. Shift+Tab wraps to it from no focus.
xdotool mousemove --window "$window" 180 464 mousedown 1 mousemove --window "$window" 810 450 \
    mouseup 1 key shift+Tab
wait_for_frame "$pid" "$window" build/hud-focus.png '
    p{32,440}.r > 0.8 && p{50,134}.b > 0.95'
xdotool key Return
wait_for_frame "$pid" "$window" build/hud-reset.png '
    p{50,134}.b < 0.5 && p{818,458}.r > 0.5 && p{776,416}.b < 0.6'
xdotool key Escape
wait "$pid"

# Over rock the box is blocked. Paint previews on that same surface.
start_demo "$1" previews
xdotool mousemove --window "$window" 720 460
wait_for_frame "$pid" "$window" build/previews.png '
    max(p{720,460}.r,p{724,460}.r) > 0.7 && p{720,460}.g < 0.5'
xdotool key Tab
wait_for_frame "$pid" "$window" build/paint-preview.png 'p{720,460}.g > 0.6'
xdotool click 1 mousemove --window "$window" 800 100
wait_for_frame "$pid" "$window" build/paint-applied.png 'p{720,460}.g > 0.9'
xdotool key Escape
wait "$pid"
