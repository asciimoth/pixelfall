#!/usr/bin/env bash
set -euo pipefail

export SDL_VIDEO_DRIVER=x11 VK_DRIVER_FILES="${LAVAPIPE_ICD:?Enter nix develop first}"
export PIXELFALL_LOG_LEVEL=info
port=$((20000 + RANDOM))
game=$1
lan=(--broadcast 127.255.255.255 "$((53000 + RANDOM % 10000))")
dir=$(mktemp -d build/menu.XXXXXX)
pids=()
cleanup() {
    for p in "${pids[@]}"; do kill "$p" 2>/dev/null || true; done
    cat "$dir"/*.log
    rm -rf "$dir"
}
trap cleanup EXIT

# An explicit request cannot override a missing or false coop opt-in.
echo 'game.name="Private"' >"$dir/init.lua"
for json in '{}' '{"coop":false,"menu":true}'; do
    echo "$json" >"$dir/game.json"
    if "$game" run "./$dir" --host "$port" "${lan[@]}" --headless --ticks 1 >"$dir/disabled.log"; then exit 1; fi
    grep -q "requires coop" "$dir/disabled.log"
    if "$game" run "./$dir" --join 127.0.0.1 "$port" --headless >"$dir/disabled.log"; then exit 1; fi
    grep -q "requires coop" "$dir/disabled.log"
    if "$game" run "./$dir" --direct --host "$port" "${lan[@]}" --headless --ticks 1 >"$dir/disabled.log"; then exit 1; fi
    grep -q "requires coop" "$dir/disabled.log"
done

# The host can switch roles while sampling. Drop the tap, held controls and
# message together, skip the spectator tick and resume on promotion.
echo '{"menu":true}' >"$dir/game.json"
cat >"$dir/init.lua" <<'LUA'
game.name = "Role change"
assert(menu.info().round == 1, "tick limit must stop a headless restart")
function window.on_sample(s)
    if s.step == 1 then
        window.press{op="kick"}
        net.send_host("stale", true)
        assert(menu.assign(0, "spectator"))
        return {left=true}
    end
    assert(s.step == 3 and s.editable and s.slot == 0)
    return {right=true}
end
function net.on_client_message() error("stale message") end
function game.on_tick(t)
    if t == "2" then assert(menu.assign(0, "player")) end
    if t == "3" then
        assert(world.input[0].right)
        menu.finish()
    else
        assert(not world.input[0])
    end
end
LUA
"$game" run "./$dir" --headless --ticks 3 >"$dir/role.log"

wait_log() {
    for _ in {1..120}; do
        if [[ $(grep -c "$2" "$dir/$1.log" || true) -ge ${3:-1} ]]; then return; fi
        sleep 0.05
    done
    echo "Missing $2 in $1"
    exit 1
}

"$game" run demos/menu --seed 42 --host "$port" "${lan[@]}" >"$dir/host.log" &
pids+=("$!")
id=$(timeout 5 xdotool search --sync --onlyvisible --pid "${pids[0]}")
xdotool windowfocus "$id"
if "$game" run demos/arena --headless --join 127.0.0.1 "$port" >"$dir/wrong.log"; then exit 1; fi
grep -q "Game name does not match host" "$dir/wrong.log"
"$game" run demos/menu --headless --join 127.0.0.1 "$port" >"$dir/early.log" &
pids+=("$!")
wait_log host "Lobby slot 1 waiting"
sleep 0.25
magick import -window "$id" build/menu.png
if grep -q "Game seed" "$dir/host.log"; then exit 1; fi

# Replace the entire decimal seed and launch without recreating the window.
xdotool mousemove --window "$id" 400 232 click 1
xdotool type --delay 15 18446744073709551615
xdotool key Return Return
wait_log host 'Game seed=18446744073709551615'
wait_log early "Joined as player"
"$game" run demos/menu --headless --join 127.0.0.1 "$port" >"$dir/late.log" &
pids+=("$!")
wait_log host "Lobby slot 2 waiting"
xdotool key F2
sleep 0.35
if grep -q "Joined as" "$dir/late.log"; then exit 1; fi
# Admit the late arrival as a spectator.
xdotool mousemove --window "$id" 914 398 click 1
wait_log late "Joined as spectator"
xdotool key Escape Escape
wait_log early "Menu opened" 2
wait_log late "Menu opened" 2
sleep 0.2
xdotool key Return
wait_log early "Joined as player" 2
wait_log late "Joined as player"
xdotool key Escape
wait_log host "Menu opened" 3
sleep 0.25
# Kick the second client from the waiting room.
xdotool mousemove --window "$id" 1054 426 click 1
wait_log host "Lobby slot 2 left"
xdotool key Escape
wait "${pids[0]}"

# Pixelfall starts offline. Use the custom fields and buttons to host, then
# verify a late client enters the running world without any host input.
"$game" run demos/default --seed 42 "${lan[@]}" --lobby-name "Test room" --no-advertise >"$dir/pixelfall.log" &
host=$!
pids+=("$host")
id=$(timeout 5 xdotool search --sync --onlyvisible --pid "$host")
xdotool windowfocus "$id" mousemove 0 0
sleep 0.35
magick import -window "$id" build/pixelfall-menu.png
if grep -Eq "Hosting lobby|Game seed|Role: host" "$dir/pixelfall.log"; then exit 1; fi
# A long seed or port must never submit a truncated prefix.
xdotool key Tab
xdotool type --delay 10 184467440737095516150
xdotool key Return Return Escape
sleep 0.15
if grep -q "Game seed" "$dir/pixelfall.log"; then exit 1; fi
xdotool mousemove --window "$id" 450 308 click 1
xdotool type --delay 15 57017
xdotool key ctrl+c ctrl+a 9 ctrl+a ctrl+v Tab Tab
xdotool type --delay 15 655359
xdotool mousemove --window "$id" 780 520 click 1
sleep 0.15
if grep -q "Hosting lobby" "$dir/pixelfall.log"; then exit 1; fi
xdotool key Escape
xdotool mousemove --window "$id" 650 520 click 1
xdotool type --delay 15 "$port"
xdotool mousemove --window "$id" 780 520 click 1
wait_log pixelfall "Hosting lobby on UDP $port"
"$game" run demos/default --headless --join 127.0.0.1 "$port" >"$dir/guest.log" &
pids+=("$!")
wait_log pixelfall "Lobby slot 1 waiting"
sleep 0.25
# Enable announcements while hosting. The setting must survive launch.
xdotool mousemove --window "$id" 720 338 click 1
sleep 0.15
magick import -window "$id" build/pixelfall-lobby.png
xdotool mousemove --window "$id" 640 612 click 1
wait_log pixelfall "Game seed=57017"
wait_log guest "Joined as player 2"
"$game" run demos/default "${lan[@]}" >"$dir/viewer.log" &
viewer_pid=$!
pids+=("$viewer_pid")
viewer=$(timeout 5 xdotool search --sync --onlyvisible --pid "$viewer_pid")
xdotool windowraise "$viewer" windowfocus "$viewer"
# Join the suggested lobby without filling in the non-default port.
sleep 0.65
magick import -window "$viewer" build/pixelfall-lan.png
if grep -q 'Joining lobby' "$dir/viewer.log"; then exit 1; fi
xdotool mousemove --window "$viewer" 640 580 click 1
wait_log viewer "Joining lobby on UDP $port"
wait_log viewer "Joined as player 3 at tick [1-9][0-9]*"
xdotool windowraise "$id" windowfocus "$id" key F2
sleep 0.35
magick import -window "$id" build/pixelfall-roster.png
xdotool mousemove --window "$id" 790 364 click 1
xdotool windowraise "$viewer" windowfocus "$viewer"
sleep 0.35
xdotool key q
sleep 0.35
magick import -window "$viewer" build/pixelfall-player.png
xdotool windowraise "$id" windowfocus "$id" key Escape Escape
wait_log pixelfall "Menu opened" 2
wait_log guest "Menu opened" 2
wait_log viewer "Menu opened" 2
# Operating the roster must not paint the world below it.
grep -q ' INFO tick=.* actions=0$' "$dir/pixelfall.log"
grep -q ' INFO tick=.* actions=1$' "$dir/viewer.log"
xdotool key Escape
wait "$host"
wait_log viewer "Host disconnected"
xdotool windowraise "$viewer" windowfocus "$viewer"
# Disconnect notices should yield to the normal shortcuts after a solo run.
footer() {
    magick "$1" -gravity South -crop 1280x40+0+0 +repage -format '%#' info:
}
shortcuts=$(footer build/pixelfall-menu.png)
sleep 0.25
magick import -window "$viewer" build/pixelfall-disconnected.png
test "$(footer build/pixelfall-disconnected.png)" != "$shortcuts"
xdotool key Return
wait_log viewer "Game seed=57017"
sleep 0.25
xdotool key Escape
wait_log viewer "Menu opened" 3
sleep 0.35
magick import -window "$viewer" build/pixelfall-return.png
test "$(footer build/pixelfall-return.png)" = "$shortcuts"
xdotool key Escape
wait "$viewer_pid"

# An admitted arena client must see the host's initialized board on entry.
# Story, duel and teams reuse the same host, window and surviving connections.
mkdir "$dir/pilot"
cp demos/arena/*.lua demos/arena/game.json "$dir/pilot/"
cat >>"$dir/pilot/init.lua" <<'LUA'
local initial = menu.info()
assert(initial.mode ~= "story" and initial.shared.pilots["p"..initial.slot])
LUA
"$game" run demos/arena --seed 32 --host "$port" "${lan[@]}" >"$dir/arena.log" &
host=$!
pids+=("$host")
id=$(timeout 5 xdotool search --sync --onlyvisible --pid "$host")
xdotool windowfocus "$id" mousemove 0 0
join_pilot() {
    "$game" run "./$dir/pilot" --headless --join 127.0.0.1 "$port" >"$dir/$1.log" &
    pids+=("$!")
}
join_pilot rival
wait_log arena "Lobby slot 1 waiting"
join_pilot reserve
wait_log arena "Lobby slot 2 waiting"
sleep 0.25
magick import -window "$id" build/arena-lobby.png
xdotool key Return
wait_log arena "Game seed=32"
sleep 0.25
magick import -window "$id" build/arena-story.png
# Up is lit for the first signal. Answer it to charge the first circuit.
xdotool key Up
sleep 0.2
magick import -window "$id" build/arena-charge.png
test "$(magick build/arena-story.png -format '%[fx:p{350,420}.r<0.4]' info:)" = 1
test "$(magick build/arena-charge.png -format '%[fx:p{350,420}.r>0.9]' info:)" = 1
xdotool key Escape
wait_log arena "Menu opened" 2
sleep 0.2
xdotool key Right Return
wait_log rival "Joined as player 2"
wait_log reserve "Joined as spectator 3"
xdotool key F2
sleep 0.25
xdotool mousemove --window "$id" 1030 354 click 1
wait_log rival "Removed by host"
wait_log reserve "Lobby role changed to player"
xdotool key Escape Escape
wait_log arena "Menu opened" 3
sleep 0.2
xdotool key Right Return
wait_log reserve "Joined as player 3"
join_pilot substitute
wait_log substitute "Joined as spectator 2"
# With seed 32 the first signal is Up. The host misses and starts round two.
xdotool key Left Return
wait_log substitute "Lobby role changed to player"
kill -INT "$host"
wait "$host"
wait_log substitute "Host disconnected"
wait_log reserve "Host disconnected"

# A request can launch the game from inside the network pump. The first
# admission must already include the host's gameplay data. Revoke the stream,
# readmit the same peer as a spectator and promote it without a third load.
echo '{"menu":true,"coop":true}' >"$dir/game.json"
cat >"$dir/menu.lua" <<'LUA'
function menu.on_change(s)
    if s.link ~= "client" then return end
    assert(not s.options and not s.shared)
    assert(menu.request(s.playing and "watch" or "start"))
end
function menu.on_request(slot, value)
    assert(slot == 1 and value == "start")
    menu.start("default", {level=3})
end
LUA
cat >"$dir/init.lua" <<'LUA'
game.name = "Request"
local initial = menu.info()
if initial.host then
    function menu.on_change() menu.publish({ready=true}) end
    function menu.on_request(slot, role)
        assert(slot == 1)
        assert(menu.assign(slot, role == "watch" and "spectator" or role))
    end
    function net.on_client_message(slot, topic)
        assert(slot == 1 and topic == "playing")
        game.log("info", "Player message received")
    end
else
    assert(initial.options.level == 3 and initial.shared.ready)
    local last
    function game.on_view()
        local role = menu.info().roles[initial.slot]
        if role == last then return end
        last = role
        if not initial.saved then
            menu.save(true)
            assert(menu.request("waiting"))
        elseif role == "spectator" then
            net.send_host("watching", true)
            assert(menu.request("player"))
        else
            net.send_host("playing", true)
        end
    end
end
LUA
# Stop inside a burst of skipped views. The peer still needs the final tick.
"$game" run "./$dir" --headless --host "$port" "${lan[@]}" --ticks 86 --loss-test >"$dir/request-host.log" &
host=$!
pids+=("$host")
wait_log request-host "Hosting lobby"
"$game" run "./$dir" --headless --join 127.0.0.1 "$port" >"$dir/request-peer.log" &
peer=$!
pids+=("$peer")
wait_log request-peer "Joined as spectator"
wait_log request-peer "Lobby role changed to player"
wait_log request-host "Player message received"
wait "$peer"
wait "$host"
grep -q 'tick=86 stream' "$dir/request-peer.log"

# Matching lobby metadata does not guarantee matching gameplay scripts.
echo 'game.name = menu.info().host and "Host" or "Guest"' >"$dir/init.lua"
"$game" run "./$dir" --headless --host "$port" "${lan[@]}" >"$dir/mismatch-host.log" &
host=$!
pids+=("$host")
wait_log mismatch-host "Hosting lobby"
if "$game" run "./$dir" --headless --join 127.0.0.1 "$port" >"$dir/mismatch-peer.log"; then exit 1; fi
grep -q 'Game name does not match host' "$dir/mismatch-peer.log"
kill -INT "$host"
wait "$host"
