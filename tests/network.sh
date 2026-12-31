#!/usr/bin/env bash
set -euo pipefail

export PIXELFALL_LOG_LEVEL=info

port=$((20000 + RANDOM))
dir=build/network
mkdir -p "$dir"
pids=()
relays=()
stalled=
cleanup() {
    if [[ -n $stalled ]]; then kill -CONT "$stalled" 2>/dev/null || true; fi
    for pid in "${pids[@]}" "${relays[@]}"; do
        kill "$pid" 2>/dev/null || true
    done
    wait
    for log in "$dir"/*.log; do
        echo "--- $log"
        cat "$log"
    done
}
trap cleanup EXIT

game=$1
demo=demos/default
direct=("$game" run "$demo" --direct)
relay=$2
check_replay=$3
"$game" --help | grep -q -- '--beam-test'
"$game" --help | grep -q -- '--debug'
"$game" run "$demo" --seed 57017 --help | grep -q -- '--seed N'
for workers in 0 9 -1 invalid; do
    if "$game" run "$demo" --workers "$workers" --headless --ticks 1 >"$dir/workers.log"; then exit 1; fi
    grep -q ' ERROR Invalid options' "$dir/workers.log"
done
if "$game" run --headless --ticks 1 >"$dir/no-game.log"; then exit 1; fi
grep -q ' ERROR Missing game name or path' "$dir/no-game.log"
if "$game" run "$demo" demos/minimal --headless --ticks 1 >"$dir/two-games.log"; then exit 1; fi

PIXELFALL_LOG_LEVEL=warn "$game" run "$demo" --headless --ticks 1 >"$dir/quiet.log"
test ! -s "$dir/quiet.log"
PIXELFALL_LOG_LEVEL=off "${direct[@]}" --log-level debug --headless --ticks 1 >"$dir/debug.log"
grep -q ' INFO Game seed=57017$' "$dir/debug.log"
grep -q ' DEBUG Session settings' "$dir/debug.log"
grep -q ' INFO tick=1 ' "$dir/debug.log"
if "$game" run "$demo" --log-level invalid --headless --ticks 1 >"$dir/invalid.log"; then
    exit 1
fi
grep -q ' ERROR Log level' "$dir/invalid.log"
if "$game" run "$demo" --beam-test --demo --headless --ticks 1 >"$dir/conflict.log"; then
    exit 1
fi
grep -q ' ERROR .*cannot use --demo' "$dir/conflict.log"

# Fail before touching the recording. With no configured seed, the logged
# random seed must reproduce the same starting world.
mkdir -p "$dir/custom"
echo '{"coop":true}' >"$dir/custom/game.json"
echo 'error("startup failed")' >"$dir/custom/init.lua"
echo untouched >"$dir/random.pfr"
if "$game" run "$dir/custom" --headless --ticks 2 --record "$dir/random.pfr" >"$dir/startup.log"; then
    exit 1
fi
grep -q ' ERROR .*init\.lua.*startup failed' "$dir/startup.log"
grep -qx untouched "$dir/random.pfr"
: >"$dir/custom/init.lua"
if "$game" run "$dir/custom" --headless --ticks 2 >"$dir/no-name.log"; then exit 1; fi
grep -q ' ERROR .*game.name is required' "$dir/no-name.log"
cat >"$dir/custom/init.lua" <<'LUA'
game.name = "Custom"
function game.on_world(seed)
    assert(type(seed) == "string")
    game.log("info", "World seed", seed)
end
LUA
"$game" run "$dir/custom" --headless --ticks 2 --record "$dir/random.pfr" >"$dir/random.log"
seed=$(sed -n 's/.* INFO Game seed=\([0-9]*\)$/\1/p' "$dir/random.log")
grep -q " INFO World seed $seed$" "$dir/random.log"
"$game" run "$dir/custom" --headless --seed "$seed" --ticks 2 --record "$dir/repeated.pfr" >"$dir/repeated.log"
# Compare the header (including the initial digest) before async deliveries.
cmp -n 28 "$dir/random.pfr" "$dir/repeated.pfr"

for seed in 0 18446744073709551615; do
    "${direct[@]}" --headless --seed "$seed" --ticks 2 --record "$dir/seed.pfr" >"$dir/seed.log"
    grep -q " INFO Game seed=$seed$" "$dir/seed.log"
    "${direct[@]}" --headless --seed 1 --ticks 18446744073709551615 --replay "$dir/seed.pfr" >"$dir/seed-replay.log"
    grep -q " INFO Game seed=$seed$" "$dir/seed-replay.log"
    # The recorded seed must reach the callback before terrain generation. A game
    # with different physical masks must reject the recording at the header.
    if "$game" run "$dir/custom" --headless --replay "$dir/seed.pfr" >"$dir/wrong-mask.log"; then
        exit 1
    fi
    grep -q 'invalid or incompatible recording header' "$dir/wrong-mask.log"
    "$game" run "$dir/custom" --headless --seed "$seed" --ticks 2 --record "$dir/world.pfr" >"$dir/world.log"
    "$game" run "$dir/custom" --headless --seed 1 --replay "$dir/world.pfr" >"$dir/world-replay.log"
    grep -q " INFO World seed $seed$" "$dir/world-replay.log"
done
for ticks in 0 18446744073709551616; do
    if "${direct[@]}" --headless --ticks "$ticks" --replay "$dir/seed.pfr" >"$dir/bad-ticks.log"; then
        exit 1
    fi
done
for seed in '' -1 +1 ' 1' 1x 18446744073709551616; do
    if "$game" run "$demo" --headless --ticks 1 --seed "$seed" >"$dir/bad-seed.log"; then exit 1; fi
done
if "$game" run "$demo" --headless --ticks 1 --seed 0 --seed 1 >"$dir/bad-seed.log"; then exit 1; fi
if "$game" run "$demo" --headless --ticks 1 --seed >"$dir/bad-seed.log"; then exit 1; fi

wait_log() {
    for _ in {1..100}; do
        if grep -q "$1" "$2"; then return; fi
        sleep 0.02
    done
    return 1
}

wait_listening() {
    wait_log 'Listening on UDP ' "$1"
}

start_host() {
    local name=$1 ticks=$2
    shift 2
    local log="$dir/$name.log"
    : >"$log"
    "${direct[@]}" --seed 57017 --headless --host "$port" --ticks "$ticks" "$@" >"$log" 2>&1 &
    pids+=("$!")
    wait_listening "$log"
}

wait_players() {
    for pid in "${pids[@]}"; do
        wait "$pid"
    done
    pids=()
}

check_past_tick() {
    grep -q 'past requested tick 1' "$1"
    grep -q ' ERROR Session failed at tick 0$' "$1"
    if grep -q ' INFO Joined as player ' "$1"; then exit 1; fi
}

check_stream() {
    grep -Eq " INFO tick=$2 stream rx=[1-9][0-9]* tx=[1-9][0-9]* actions=$3$" "$1"
    if grep -q 'unconfirmed edits' "$1"; then exit 1; fi
}

# A Lua-only client uses the ordinary action queue. Replaying the host must
# reproduce lobby transitions even before the first input and after departure.
cat >"$dir/custom/init.lua" <<'LUA'
game.name = "Controllers"
local sent, refilled, left
local grabbing, grabbed, dragged
local received = ""
function game.on_player_join(slot)
    if slot == 1 then assert(world.player[slot]) end
end
function game.on_player_leave(slot)
    if slot == 1 then left = true end
end
function game.on_tick()
    local p = world.player[1]
    if grabbed and not dragged then
        assert(p.input.op == "drag" and p.input.x == -10 and p.input.y == 360)
        dragged = true
    elseif p and p.input and p.input.op == "grab" then
        assert(not grabbed and p.input.x == 202 and p.input.y == 405 and p.input.right)
        world.place_player(0, 200, 400)
        world.place_player(1, 230, 400)
        grabbed = true
    elseif p and p.input and p.input.tap then
        if not p.x then world.place_player(1, 317, 571) end
        received = received .. p.input.op
        world.input[1] = {}
        assert(world.player[1].input.op == "idle")
    end
    game.state = received .. tostring(left)
end
function game.on_view()
    assert(net.lobby.count == 2 and #world.chunks() > 0)
    local slot = net.lobby.slot
    if not sent then
        world.input[slot] = {op="toggle_flight"}
        world.input[slot] = {op="jump"}
        for i = 1, 30 do world.input[slot] = {op="kick"} end
        assert(not pcall(function() world.input[slot] = {op="kick"} end))
        sent = true
    elseif not refilled and world.player[slot].x then
        -- The first confirmed action frees a queue slot before this callback.
        world.input[slot] = {op="dig"}
        refilled = true
    end
end
-- Once the queue empties, send a signed target only while the grab is
-- pending. The host must still use it on the tick after pickup.
function window.on_sample(s)
    if not refilled then return end
    if s.pending == 0 then
        if grabbing then return end
        window.press{op="grab", x=202, y=405}
        grabbing = true
    end
    if grabbing then return {op="drag", x=-10, y=360, right=true} end
end
function game.on_stop()
    local expected = "toggle_flightjump" .. ("kick"):rep(30) .. "dig"
    assert(grabbing or (received == expected and dragged and left), received)
    game.log("info", "Controller stopped")
end
LUA
"$game" run "$dir/custom" --headless --host "$port" --ticks 128 --record "$dir/play.pfr" >"$dir/play.log" 2>&1 &
pids+=("$!")
wait_listening "$dir/play.log"
"$game" run "$dir/custom" --headless --join 127.0.0.1 "$port" --ticks 96 >"$dir/controller.log" 2>&1
check_stream "$dir/controller.log" 96 34
wait_players
"$game" run "$dir/custom" --headless --replay "$dir/play.pfr" >"$dir/play-replay.log"
for log in play controller play-replay; do
    grep -q ' INFO Controller stopped$' "$dir/$log.log"
done

# Stop before opening a window to check launch roles headlessly.
cat >"$dir/custom/init.lua" <<'LUA'
game.name = "Pixelfall"
function game.on_role(role)
    error("launch role " .. role .. " debug=" .. tostring(game.debug))
end
LUA
check_role() {
    local role=$1 debug=$2
    shift 2
    if PIXELFALL_PORT="$port" "$game" run "$dir/custom" "$@" >"$dir/role.log"; then exit 1; fi
    grep -q " ERROR .*launch role $role debug=$debug$" "$dir/role.log"
}
check_role host false
check_role host true --debug --debug
check_role host false --local
for flag in --host --join --solo; do
    args=("$flag")
    if [[ $flag == --join ]]; then args+=(127.0.0.1); fi
    if [[ $flag != --solo ]]; then args+=("$port"); fi
    if "$game" run "$dir/custom" --local "${args[@]}" >"$dir/conflict.log"; then exit 1; fi
    grep -q 'Invalid options' "$dir/conflict.log"
done

# The recording includes the spectator's membership changes. Its presence
# must leave the world unchanged. A later join cannot go back to tick 1.
start_host watch 48 --record "$dir/watch.pfr"
"${direct[@]}" --headless --join 127.0.0.1 "$port" --ticks 12 >"$dir/watch-peer.log" 2>&1
check_stream "$dir/watch-peer.log" 12 0
if "${direct[@]}" --headless --join 127.0.0.1 "$port" --ticks 1 >"$dir/late.log" 2>&1; then
    exit 1
fi
check_past_tick "$dir/late.log"
wait_players
"${direct[@]}" --seed 57017 --headless --ticks 48 --record "$dir/solo.pfr" >"$dir/solo.log"
"${direct[@]}" --headless --replay "$dir/watch.pfr" >"$dir/watch-replay.log"
result=$(awk '/ INFO tick=48 / {print $3, $4}' "$dir/solo.log")
test -n "$result"
grep -Fq "$result " "$dir/watch.log"
grep -Fq "$result " "$dir/watch-replay.log"

# Ctrl+C leaves a joined client on the normal shutdown path, releases its
# slot, and finishes the host's recording when the host is interrupted.
start_host interrupt 3600 --record "$dir/interrupt.pfr"
host_pid=${pids[0]}
# Only --local opts into joining this port, even for the same game name.
check_role host false
check_role host true --direct --debug --seed 42
check_role client false --local
check_role client true --local --debug
# Reject a different material catalog even when the game name matches.
echo 'game.name = "Pixelfall"' >"$dir/custom/init.lua"
if timeout 5s "$game" run "$dir/custom" --headless --join 127.0.0.1 "$port" >"$dir/wrong-catalog.log" 2>&1; then
    exit 1
fi
grep -q ' ERROR Incompatible protocol or room' "$dir/wrong-catalog.log"
cp "$demo/materials.lua" "$dir/custom/"
# Game names are case-sensitive even when the window titles match.
echo 'require("materials") game.name = "pixelfall"; window.title = "Pixelfall"' >"$dir/custom/init.lua"
if timeout 5s "$game" run "$dir/custom" --headless --join 127.0.0.1 "$port" >"$dir/wrong-game.log" 2>&1; then
    exit 1
fi
grep -q ' ERROR Game name does not match host' "$dir/wrong-game.log"
if grep -q ' INFO Joined as player ' "$dir/wrong-game.log"; then exit 1; fi
if grep -Eq ' INFO Player [0-9]+ joined ' "$dir/interrupt.log"; then exit 1; fi

echo 'require("materials") game.name = "Pixelfall"; window.title = "Another title"' >"$dir/custom/init.lua"
"$game" run "$dir/custom" --headless --join 127.0.0.1 "$port" >"$dir/interrupt-peer.log" 2>&1 &
peer_pid=$!
pids+=("$peer_pid")
wait_log ' INFO Joined as player 2 ' "$dir/interrupt-peer.log"
kill -INT "$peer_pid"
wait "$peer_pid"
pids=("$host_pid")
grep -Eq ' INFO tick=[0-9]+ stream ' "$dir/interrupt-peer.log"
wait_log ' INFO Player 2 disconnected ' "$dir/interrupt.log"
"${direct[@]}" --headless --join 127.0.0.1 "$port" >"$dir/interrupt-rejoin.log" 2>&1 &
pids+=("$!")
wait_log ' INFO Joined as player 2 ' "$dir/interrupt-rejoin.log"
kill -INT "$host_pid"
wait_players
"${direct[@]}" --headless --replay "$dir/interrupt.pfr" >"$dir/interrupt-replay.log"
result=$(awk '/ INFO tick=/ {print $3, $4}' "$dir/interrupt.log")
test -n "$result"
grep -Fq "$result " "$dir/interrupt-replay.log"
tick=${result%% *}
check_stream "$dir/interrupt-rejoin.log" "${tick#tick=}" 0

# Stop during a burst. The final reliable view must precede END.
start_host host 149 --demo --loss-test --record "$dir/game.pfr"
for i in {1..4}; do
    sleep 0.1
    "${direct[@]}" --headless --join 127.0.0.1 "$port" --demo >"$dir/peer$i.log" 2>&1 &
    pids+=("$!")
done
wait_players
"${direct[@]}" --headless --replay "$dir/game.pfr" >"$dir/replay.log"
result=$(awk '/ INFO tick=149 / {print $3, $4}' "$dir/host.log")
test -n "$result"
grep -Eq 'dropped=[1-9]' "$dir/host.log"
for i in {1..4}; do
    check_stream "$dir/peer$i.log" 149 '[1-9][0-9]*'
done
grep -Fq "$result " "$dir/replay.log"

# Impair actual UDP traffic in both directions, including handshake, inputs,
# view deltas and shutdown. Give every peer its own socket and packet counters.
start_peer() {
    local name=$1 mode=$2 log="$dir/$1-link.log" listen
    shift 2
    : >"$log"
    "$relay" "$port" "$@" >"$log" 2>&1 &
    relays+=("$!")
    wait_listening "$log"
    listen=$(awk '/^Listening on UDP / {print $4}' "$log")
    "${direct[@]}" --headless --join 127.0.0.1 "$listen" "$mode" >"$dir/$name.log" 2>&1 &
    pids+=("$!")
}

stop_relays() {
    kill "${relays[@]}"
    for pid in "${relays[@]}"; do wait "$pid"; done
    relays=()
}

start_host wifi 240 --demo --record "$dir/wifi.pfr"
# Base RTT (ms), added one-way jitter (ms), loss per thousand datagrams.
start_peer near --demo 5 5 0
start_peer home --demo 10 5 1
start_peer busy --demo 20 5 10
start_peer disrupted --demo 20 5 20 --disrupt
wait_players
stop_relays

"${direct[@]}" --headless --replay "$dir/wifi.pfr" >"$dir/wifi-replay.log"
"$check_replay" "$dir/wifi.pfr"
for name in wifi wifi-replay; do
    grep -q ' INFO room trace=' "$dir/$name.log"
done
result=$(awk '/ INFO tick=240 / {print $3, $4}' "$dir/wifi.log")
test -n "$result"
grep -Fq "$result " "$dir/wifi-replay.log"
# The second demo stamp at 3 s falls inside the 250 ms blackout.
grep -q ' actions=2$' "$dir/wifi.log"
for name in near home busy disrupted; do
    check_stream "$dir/$name.log" 240 2
done
for direction in up down; do
    grep -Eq "^$direction packets=[1-9][0-9]* lost=0 " "$dir/near-link.log"
    for name in home busy disrupted; do
        grep -Eq "^$direction .* lost=[1-9]" "$dir/$name-link.log"
    done
    grep -Eq "^$direction .* burst=6 outage=[0-9]+ reordered=[1-9][0-9]* duplicated=1$" \
        "$dir/disrupted-link.log"
done
# The client samples every tick. A full view window can leave the host
# silent for the entire outage while it waits for acknowledgments.
grep -Eq '^up .* outage=[1-9]' "$dir/disrupted-link.log"

# A stalled viewer and a late join must catch up after fracture and splash.
start_host beam 810 --beam-test --loss-test --record "$dir/beam.pfr"
# An interactive client must never take control of a scripted player.
if "${direct[@]}" --headless --join 127.0.0.1 "$port" --ticks 1 >"$dir/wrong-script.log" 2>&1; then
    exit 1
fi
grep -q 'Incompatible protocol or room' "$dir/wrong-script.log"
"${direct[@]}" --headless --join 127.0.0.1 "$port" --beam-test >"$dir/beam-peer.log" 2>&1 &
pids+=("$!")
# The first viewer starts at tick zero.
for _ in {1..100}; do
    if grep -q 'Player 2 joined' "$dir/beam.log"; then break; fi
    sleep 0.02
done
grep -q 'Player 2 joined' "$dir/beam.log"
# Suspend an actual client, including ENet servicing, for over ten seconds.
"${direct[@]}" --headless --join 127.0.0.1 "$port" --beam-test >"$dir/stalled.log" 2>&1 &
stalled=$!
pids+=("$stalled")
for _ in {1..100}; do
    if grep -q 'Player 3 joined' "$dir/beam.log"; then break; fi
    sleep 0.02
done
grep -q 'Player 3 joined' "$dir/beam.log"
kill -STOP "$stalled"
"${direct[@]}" --headless --join 127.0.0.1 "$port" --beam-test --ticks 700 >"$dir/beam-clock.log" 2>&1
check_stream "$dir/beam-clock.log" 700 0
kill -CONT "$stalled"
stalled=
if "${direct[@]}" --headless --join 127.0.0.1 "$port" --beam-test --ticks 1 >"$dir/beam-past.log" 2>&1; then
    exit 1
fi
check_past_tick "$dir/beam-past.log"
# The first window must survive jitter and become the live delta baseline.
start_peer beam-late --beam-test 20 5 10
wait_players
stop_relays
"${direct[@]}" --headless --replay "$dir/beam.pfr" >"$dir/beam-replay.log" 2>&1
for name in beam beam-replay; do
    grep -Eq ' INFO beam trace=[0-9a-f]+ ejected=[1-9][0-9]* landed=[1-9]' "$dir/$name.log"
    grep -q ' INFO tick=810 ' "$dir/$name.log"
    awk '/ INFO beam / {print $4,$5,$6,$7,$8} / INFO tick=/ {print $3,$4}' "$dir/$name.log" >"$dir/$name.trace"
done
grep -q ' INFO Joined as player 2 at tick 0 ' "$dir/beam-peer.log"
awk '/ INFO Joined as player / && $9 >= 700 {ok = 1} END {exit !ok}' "$dir/beam-late.log"
for name in beam-peer stalled beam-late; do
    check_stream "$dir/$name.log" 810 0
done
cmp "$dir/beam.trace" "$dir/beam-replay.trace"

# A viewer leaving after the first scripted cut must not reset P2's
# action sequence before the second cut at tick 92.
start_host beam-leave 100 --beam-test --record "$dir/beam-leave.pfr"
"${direct[@]}" --headless --join 127.0.0.1 "$port" --beam-test --ticks 12 >"$dir/beam-leave-peer.log" 2>&1
wait_players
"${direct[@]}" --seed 57017 --headless --beam-test --ticks 100 --record "$dir/beam-solo.pfr" >"$dir/beam-solo.log"
cmp "$dir/beam-leave.pfr" "$dir/beam-solo.pfr"

# Stream clients skip updates under pressure and have no world digest. Check
# the final reliable view, cumulative acknowledgments and the host replay.
start_host stream 245 --loss-test --demo --record "$dir/stream.pfr"
start_peer stream-wifi --demo 20 5 10 --disrupt
sleep 0.3
"${direct[@]}" --headless --join 127.0.0.1 "$port" --ticks 89 >"$dir/stream-stop.log" 2>&1
grep -q ' INFO tick=89 stream ' "$dir/stream-stop.log"
if "${direct[@]}" --headless --join 127.0.0.1 "$port" --ticks 1 >"$dir/stream-past.log" 2>&1; then
    exit 1
fi
check_past_tick "$dir/stream-past.log"
wait_players
stop_relays
grep -Eq ' INFO tick=245 stream rx=[1-9][0-9]* .* actions=2$' "$dir/stream-wifi.log"
grep -Eq '^down .* burst=6 ' "$dir/stream-wifi-link.log"
grep -Eq '^up .* burst=6 outage=[1-9]' "$dir/stream-wifi-link.log"
"${direct[@]}" --headless --workers 1 --replay "$dir/stream.pfr" >"$dir/stream-replay.log"
result=$(awk '/ INFO tick=245 / {print $3, $4}' "$dir/stream.log")
test -n "$result"
grep -Fq "$result " "$dir/stream-replay.log"
