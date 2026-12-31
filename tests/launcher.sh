#!/usr/bin/env bash
set -euo pipefail

root=$(mktemp -d "$PWD/build/launcher.XXXXXX")
cleanup() {
    if [[ -n ${host:-} ]]; then kill "$host" 2>/dev/null || true; fi
    if [[ -n ${pid:-} ]]; then
        kill "$pid" 2>/dev/null || true
        cat build/launcher.log
    fi
    rm -rf "$root"
}
trap cleanup EXIT
export HOME="$root" XDG_DATA_HOME="$root" PIXELFALL_PATH="$root/games"
export SDL_VIDEO_DRIVER=x11 VK_DRIVER_FILES="${LAVAPIPE_ICD:?Enter nix develop first}"
export PIXELFALL_PORT=$((20000 + RANDOM)) PIXELFALL_LOG_LEVEL=info

mkdir "$root/bin" "$PIXELFALL_PATH"
binary="$root/bin/pixelfall"
cp "$1" "$binary"
(cd "$root" && "$binary" --licenses) | cmp - src/launcher/OFL.txt

start() {
    (cd "$root" && exec "$binary") >build/launcher.log 2>&1 &
    pid=$!
    id=$(timeout 5 xdotool search --sync --onlyvisible --all --pid "$pid" --name '^Pixelfall$')
    xdotool windowfocus "$id" mousemove 0 0
}

wait_for_launcher() {
    local window
    kill -0 "$pid"
    window=$(timeout 5 xdotool search --sync --onlyvisible --all --pid "$pid" --name '^Pixelfall$')
    test "$window" = "$id"
    test "$(xdotool getwindowgeometry --shell "$window")" = "$geometry"
}

finish_game() {
    game=$(timeout 8 xdotool search --sync --onlyvisible --all --pid "$pid" --name '^Afterglow$')
    # The game inherits the launcher window and keeps its native handle.
    test "$game" = "$id"
    test "$(xdotool getwindowgeometry --shell "$game")" = "$geometry"
    xdotool keydown Escape sleep 0.8 keyup Escape
    wait_for_launcher
    if grep -Eq "Listening on UDP|Joining " build/launcher.log; then exit 1; fi
}

# An empty catalogue can be closed without starting a session.
start
xdotool key Escape
wait "$pid"
pid=

# The first entry must never run while reading or changing the selection.
mkdir "$PIXELFALL_PATH/first"
echo 'error("unexpected launch")' >"$PIXELFALL_PATH/first/init.lua"
printf '{"name":"%0100d","description":"%0500d"}\n' 1 2 >"$PIXELFALL_PATH/first/game.json"
cp -R demos/afterglow "$PIXELFALL_PATH/second"
# A custom glyph belongs to the game even when its ID and list position change.
mkdir -p "$PIXELFALL_PATH/second/art" "$PIXELFALL_PATH/third" "$PIXELFALL_PATH/unused"
magick -size 10x4 xc:magenta "$PIXELFALL_PATH/second/art/mark.png"
echo '{"coop":true,"name":"Afterglow","glyph":"art/mark.png"}' >"$PIXELFALL_PATH/second/game.json"
echo '{"name":"Plain","glyph":"../second/art/mark.png"}' >"$PIXELFALL_PATH/third/game.json"
echo '{"name":"Plain"}' >"$PIXELFALL_PATH/unused/game.json"
cp "$PIXELFALL_PATH/second/art/mark.png" "$PIXELFALL_PATH/unused/glyph.png"
start
xdotool windowmove "$id" 50 70 windowsize --sync "$id" 640 360
wait_for_menu() {
    for _ in {1..40}; do
        kill -0 "$pid"
        magick import -window "$id" build/launcher.png
        if [[ $(magick build/launcher.png -format "%[fx:$1]" info:) == 1 ]]; then
            return
        fi
        sleep 0.1
    done
    echo "Expected launcher frame did not appear" >&2
    exit 1
}
# Check the selected tile's gold edge and the description scroll thumb.
wait_for_menu 'p{123,126}.r>0.8 && p{514,120}.r>0.6'
# The wide glyph keeps its proportions. An escaping path and an undeclared
# glyph.png both leave the left side of the tile available for the name.
wait_for_menu 'p{141,158}.r>0.9 && p{141,158}.b>0.9 && p{141,150}.r<0.4'
for y in 184 216; do
    test "$(magick build/launcher.png -crop "20x14+133+$y" -format '%[fx:maxima.r>0.5]' info:)" = 1
done
grep -q 'Skipping .*glyph .*third/' build/launcher.log
xdotool key Page_Down
wait_for_menu 'p{123,126}.r>0.8 && p{514,120}.r<0.4'

# Blank rows and the description aren't launch targets.
xdotool mousemove --window "$id" 200 260 click 1 mousemove --window "$id" 400 158 click 1
# Moving just across a tile boundary updates the preview without a click.
xdotool mousemove --window "$id" 200 142
wait_for_menu 'p{123,126}.r>0.8 && p{514,120}.r<0.4'
xdotool mousemove --window "$id" 200 143
wait_for_menu 'p{123,158}.r>0.8 && p{123,126}.r<0.4'
# The bare area below the short description should show the stone grain.
test "$(magick build/launcher.png -crop 140x40+330+240 -format %k info:)" -gt 1
# At this scale the old grain repeated every 144 pixels across the panel.
left=$(magick build/launcher.png -crop 34x34+308+225 +repage -format "%#" info:)
right=$(magick build/launcher.png -crop 34x34+452+225 +repage -format "%#" info:)
test "$left" != "$right"
# Keyboard navigation takes over while the pointer rests on the second tile.
for pair in "Up Down" "Left Right" "w s" "a d" "k j" "h l"; do
    read -r previous next <<<"$pair"
    xdotool key "$previous"
    wait_for_menu 'p{123,126}.r>0.8 && p{514,120}.r>0.6'
    xdotool key "$next"
    wait_for_menu 'p{123,158}.r>0.8 && p{123,126}.r<0.4'
done
# One click launches the tile under the pointer even after a keyboard change.
xdotool key Home
wait_for_menu 'p{123,126}.r>0.8'
geometry=$(xdotool getwindowgeometry --shell "$id")
xdotool click 1
finish_game
wait_for_menu 'p{123,158}.r>0.8 && p{123,126}.r<0.4'

# The selected game can be launched again from the same window.
xdotool key Return
finish_game
xdotool key Escape
wait "$pid"
pid=

# A game with a menu also returns to the launcher when its menu is closed.
cp -R demos/menu "$PIXELFALL_PATH/zz-menu"
start
geometry=$(xdotool getwindowgeometry --shell "$id")
xdotool key End Return
test "$(timeout 5 xdotool search --sync --onlyvisible --all --pid "$pid" --name '^Open Sky$')" = "$id"
xdotool key Escape
wait_for_launcher
xdotool key Escape
wait "$pid"
pid=
rm -r "$PIXELFALL_PATH/zz-menu"

# A busy loopback port is not a request to join the running game.
cp -R demos/courier "$PIXELFALL_PATH/zz-courier"
"$binary" run demos/default --host "$PIXELFALL_PORT" --no-advertise --headless >"$root/host.log" &
host=$!
for _ in {1..100}; do
    if grep -q "Listening on UDP $PIXELFALL_PORT" "$root/host.log"; then break; fi
    sleep 0.02
done
grep -q "Listening on UDP $PIXELFALL_PORT" "$root/host.log"
start
geometry=$(xdotool getwindowgeometry --shell "$id")
xdotool key End Return
timeout 5 xdotool search --sync --onlyvisible --all --pid "$pid" --name '^Courier$' >/dev/null
xdotool key Escape
wait_for_launcher
xdotool key Escape
wait "$pid"
pid=
grep -q 'Game seed=' build/launcher.log
if grep -Eq 'Joining |Listening on UDP' build/launcher.log; then exit 1; fi
kill -INT "$host"
wait "$host"
host=

# A game opened with run still exits the process directly.
"$binary" run demos/afterglow >build/launcher.log 2>&1 &
pid=$!
game=$(timeout 5 xdotool search --sync --onlyvisible --all --pid "$pid" --name '^Afterglow$')
xdotool windowfocus "$game" key Escape
wait "$pid"
pid=
