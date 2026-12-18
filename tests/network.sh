#!/usr/bin/env bash
set -euo pipefail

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
relay=$2
check_replay=$3
"$game" --help | grep -q -- '--beam-test'
if "$game" --beam-test --demo --headless --ticks 1 >"$dir/conflict.log" 2>&1; then
    exit 1
fi
grep -q 'cannot use --demo' "$dir/conflict.log"

wait_listening() {
    for _ in {1..100}; do
        if grep -q '^Listening on UDP ' "$1"; then return; fi
        sleep 0.02
    done
    return 1
}

start_host() {
    local name=$1 ticks=$2
    shift 2
    local log="$dir/$name.log"
    : >"$log"
    "$game" --headless --host "$port" --ticks "$ticks" "$@" >"$log" 2>&1 &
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
    grep -q '^Session failed at tick 0$' "$1"
    if grep -q '^Joined as player ' "$1"; then exit 1; fi
}

check_no_resync() {
    if grep -q '^Requesting checkpoint ' "$@"; then
        echo "Unexpected checkpoint request in $*" >&2
        exit 1
    fi
}

# A spectator has no brush. Its presence must leave even the recorded slot mask
# unchanged. Once it reaches tick 12, a new join cannot go back to tick 1.
start_host watch 48 --record "$dir/watch.pfr"
"$game" --headless --join 127.0.0.1 "$port" --ticks 12 >"$dir/watch-peer.log" 2>&1
grep -q '^tick=12 ' "$dir/watch-peer.log"
if "$game" --headless --join 127.0.0.1 "$port" --ticks 1 >"$dir/late.log" 2>&1; then
    exit 1
fi
check_past_tick "$dir/late.log"
wait_players
"$game" --headless --ticks 48 --record "$dir/solo.pfr" >"$dir/solo.log"
cmp "$dir/watch.pfr" "$dir/solo.pfr"

# Stop during a burst. The END message must trigger repair even without a later live frame.
start_host host 149 --demo --loss-test --record "$dir/game.pfr"
for i in {1..4}; do
    sleep 0.1
    "$game" --headless --join 127.0.0.1 "$port" --demo >"$dir/peer$i.log" 2>&1 &
    pids+=("$!")
done
wait_players
"$game" --headless --replay "$dir/game.pfr" >"$dir/replay.log"
result=$(awk '/^tick=149 / {print $1, $2}' "$dir/host.log")
test -n "$result"
grep -Eq 'dropped=[1-9]' "$dir/host.log"
for i in {1..4}; do
    grep -Fq "$result " "$dir/peer$i.log"
    grep -Eq 'repairs=[1-9].*missed=[1-9].*actions=[1-9]' "$dir/peer$i.log"
    check_no_resync "$dir/peer$i.log"
done
grep -Fq "$result " "$dir/replay.log"

# Impair actual UDP traffic in both directions, including handshake, inputs,
# repairs and shutdown. Give every peer its own socket and packet counters.
start_peer() {
    local name=$1 mode=$2 log="$dir/$1-link.log" listen
    shift 2
    : >"$log"
    "$relay" "$port" "$@" >"$log" 2>&1 &
    relays+=("$!")
    wait_listening "$log"
    listen=$(awk '/^Listening on UDP / {print $4}' "$log")
    local -a options=("$mode")
    if [[ $mode == --stream ]]; then options+=(--demo); fi
    "$game" --headless --join 127.0.0.1 "$listen" "${options[@]}" >"$dir/$name.log" 2>&1 &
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

"$game" --headless --replay "$dir/wifi.pfr" >"$dir/wifi-replay.log"
"$check_replay" "$dir/wifi.pfr"
result=$(awk '/^tick=240 / {print $1, $2}' "$dir/wifi.log")
test -n "$result"
grep -Fq "$result " "$dir/wifi-replay.log"
# The second demo stamp at 3 s falls inside the 250 ms blackout.
for name in wifi near home busy disrupted; do
    grep -F "$result " "$dir/$name.log" | grep -q ' actions=2$'
    if grep -q 'unconfirmed edits' "$dir/$name.log"; then exit 1; fi
    check_no_resync "$dir/$name.log"
done
for direction in up down; do
    grep -Eq "^$direction packets=[1-9][0-9]* lost=0 " "$dir/near-link.log"
    for name in home busy disrupted; do
        grep -Eq "^$direction .* lost=[1-9]" "$dir/$name-link.log"
    done
    grep -Eq "^$direction .* burst=6 outage=[1-9][0-9]* reordered=[1-9][0-9]* duplicated=1$" \
        "$dir/disrupted-link.log"
done
grep -Eq 'repairs=[1-9].*missed=[1-9]' "$dir/disrupted.log"

# Join again after the fracture, splash and expiration of tick one from the
# 600-tick repair ring. The late peer should start from the current world.
start_host beam 810 --beam-test --loss-test --record "$dir/beam.pfr"
"$game" --headless --join 127.0.0.1 "$port" --beam-test >"$dir/beam-peer.log" 2>&1 &
pids+=("$!")
# Only the first peer sees the complete trace from tick zero.
for _ in {1..100}; do
    if grep -q 'Player 2 joined' "$dir/beam.log"; then break; fi
    sleep 0.02
done
grep -q 'Player 2 joined' "$dir/beam.log"
# Suspend an actual client, including ENet servicing, beyond the repair ring.
"$game" --headless --join 127.0.0.1 "$port" --beam-test >"$dir/stalled.log" 2>&1 &
stalled=$!
pids+=("$stalled")
for _ in {1..100}; do
    if grep -q 'Player 3 joined' "$dir/beam.log"; then break; fi
    sleep 0.02
done
grep -q 'Player 3 joined' "$dir/beam.log"
kill -STOP "$stalled"
"$game" --headless --join 127.0.0.1 "$port" --beam-test --ticks 700 >"$dir/beam-clock.log" 2>&1
grep -q '^tick=700 ' "$dir/beam-clock.log"
kill -CONT "$stalled"
stalled=
if "$game" --headless --join 127.0.0.1 "$port" --beam-test --ticks 1 >"$dir/beam-past.log" 2>&1; then
    exit 1
fi
check_past_tick "$dir/beam-past.log"
# A fragmented checkpoint must survive jitter and transition into live repair.
start_peer beam-late --beam-test 20 5 10
wait_players
stop_relays
"$game" --headless --replay "$dir/beam.pfr" >"$dir/beam-replay.log" 2>&1
for name in beam beam-peer beam-replay; do
    grep -Eq '^beam trace=[0-9a-f]+ ejected=[1-9][0-9]* landed=[1-9]' "$dir/$name.log"
    grep -q '^tick=810 ' "$dir/$name.log"
    awk '/^beam / {print $2,$3,$4,$5,$6} /^tick=/ {print $1,$2}' "$dir/$name.log" >"$dir/$name.trace"
done
cmp "$dir/beam.trace" "$dir/beam-peer.trace"
check_no_resync "$dir"/beam-{peer,clock,late}.log
awk '/^Restored checkpoint at tick / && $5 >= 700 {ok = 1} END {exit !ok}' "$dir/beam-late.log"
result=$(awk '/^tick=810 / {print $1,$2}' "$dir/beam.log")
test "$(grep -c '^Requesting checkpoint after verified tick ' "$dir/stalled.log")" = 1
grep -q '^Resumed at verified tick ' "$dir/stalled.log"
awk '/^Restored checkpoint at tick / && $5 >= 700 {ok = 1} END {exit !ok}' "$dir/stalled.log"
grep -Fq "$result " "$dir/stalled.log"
grep -Fq "$result " "$dir/beam-late.log"
grep -Eq 'repairs=[1-9]' "$dir/beam-late.log"
cmp "$dir/beam.trace" "$dir/beam-replay.trace"

# A viewer leaving after the first scripted cut must not reset P2's
# action sequence before the second cut at tick 92.
start_host beam-leave 100 --beam-test --record "$dir/beam-leave.pfr"
"$game" --headless --join 127.0.0.1 "$port" --beam-test --ticks 12 >"$dir/beam-leave-peer.log" 2>&1
wait_players
"$game" --headless --beam-test --ticks 100 --record "$dir/beam-solo.pfr" >"$dir/beam-solo.log"
cmp "$dir/beam-leave.pfr" "$dir/beam-solo.pfr"

# Stream clients skip updates under pressure and have no world digest. Check
# the final reliable view, cumulative acknowledgments and the host replay.
start_host stream 245 --stream --loss-test --demo --record "$dir/stream.pfr"
start_peer stream-wifi --stream 20 5 10 --disrupt
sleep 0.3
"$game" --headless --stream --join 127.0.0.1 "$port" --ticks 89 >"$dir/stream-stop.log" 2>&1
grep -q '^tick=89 stream ' "$dir/stream-stop.log"
if "$game" --headless --stream --join 127.0.0.1 "$port" --ticks 1 >"$dir/stream-past.log" 2>&1; then
    exit 1
fi
check_past_tick "$dir/stream-past.log"
wait_players
stop_relays
grep -Eq '^tick=245 stream rx=[1-9][0-9]* .* actions=2$' "$dir/stream-wifi.log"
grep -Eq '^down .* burst=6 outage=[1-9]' "$dir/stream-wifi-link.log"
"$game" --headless --replay "$dir/stream.pfr" >"$dir/stream-replay.log"
result=$(awk '/^tick=245 / {print $1, $2}' "$dir/stream.log")
test -n "$result"
grep -Fq "$result " "$dir/stream-replay.log"
