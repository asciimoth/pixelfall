#!/usr/bin/env bash
set -euo pipefail

port=$((20000 + RANDOM))
dir=build/network
mkdir -p "$dir"
pids=()
relays=()
cleanup() {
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

# A spectator has no brush. Its presence must leave even the recorded slot mask
# unchanged. Once it reaches tick 12, a new join cannot go back to tick 1.
start_host watch 48 --record "$dir/watch.pfr"
"$game" --headless --join 127.0.0.1 "$port" --ticks 12 >"$dir/watch-peer.log" 2>&1
grep -q '^tick=12 ' "$dir/watch-peer.log"
if "$game" --headless --join 127.0.0.1 "$port" --ticks 1 >"$dir/late.log" 2>&1; then
    exit 1
fi
grep -q 'past requested tick 1' "$dir/late.log"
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
done
grep -Fq "$result " "$dir/replay.log"

# Impair actual UDP traffic in both directions, including handshake, inputs,
# repairs and shutdown. Give every peer its own socket and packet counters.
start_peer() {
    local name=$1 log="$dir/$1-link.log" listen
    shift
    : >"$log"
    "$relay" "$port" "$@" >"$log" 2>&1 &
    relays+=("$!")
    wait_listening "$log"
    listen=$(awk '/^Listening on UDP / {print $4}' "$log")
    "$game" --headless --join 127.0.0.1 "$listen" --demo >"$dir/$name.log" 2>&1 &
    pids+=("$!")
}

start_host wifi 240 --demo --record "$dir/wifi.pfr"
# Base RTT (ms), added one-way jitter (ms), loss per thousand datagrams.
start_peer near 5 5 0
start_peer home 10 5 1
start_peer busy 20 5 10
start_peer disrupted 20 5 20 --disrupt
wait_players
kill "${relays[@]}"
for pid in "${relays[@]}"; do wait "$pid"; done
relays=()

"$game" --headless --replay "$dir/wifi.pfr" >"$dir/wifi-replay.log"
"$check_replay" "$dir/wifi.pfr"
result=$(awk '/^tick=240 / {print $1, $2}' "$dir/wifi.log")
test -n "$result"
grep -Fq "$result " "$dir/wifi-replay.log"
# The second demo stamp at 3 s falls inside the 250 ms blackout.
for name in wifi near home busy disrupted; do
    grep -F "$result " "$dir/$name.log" | grep -q ' actions=2$'
    if grep -q 'unconfirmed edits' "$dir/$name.log"; then exit 1; fi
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
